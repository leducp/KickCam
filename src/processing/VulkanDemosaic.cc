#include "kickcam/processing/VulkanDemosaic.h"

#include <dlfcn.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <utility>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Format.h"
#include "processing/Scaling.h"

#include "demosaic.spv.h"

#define KICKCAM_VULKAN_INSTANCE_FUNCTIONS(X) \
        X(vkDestroyInstance)                     \
        X(vkEnumeratePhysicalDevices)            \
        X(vkGetPhysicalDeviceProperties)         \
        X(vkGetPhysicalDeviceProperties2)        \
        X(vkGetPhysicalDeviceFeatures2)          \
        X(vkGetPhysicalDeviceQueueFamilyProperties) \
        X(vkGetPhysicalDeviceMemoryProperties)   \
        X(vkEnumerateDeviceExtensionProperties)  \
        X(vkCreateDevice)                        \
        X(vkGetDeviceProcAddr)

#define KICKCAM_VULKAN_DEVICE_FUNCTIONS(X) \
        X(vkDestroyDevice)                     \
        X(vkGetDeviceQueue)                    \
        X(vkDeviceWaitIdle)                    \
        X(vkCreateBuffer)                      \
        X(vkDestroyBuffer)                     \
        X(vkGetBufferMemoryRequirements)       \
        X(vkAllocateMemory)                    \
        X(vkFreeMemory)                        \
        X(vkBindBufferMemory)                  \
        X(vkMapMemory)                         \
        X(vkCreateShaderModule)                \
        X(vkDestroyShaderModule)               \
        X(vkCreateDescriptorSetLayout)         \
        X(vkDestroyDescriptorSetLayout)        \
        X(vkCreatePipelineLayout)              \
        X(vkDestroyPipelineLayout)             \
        X(vkCreateComputePipelines)            \
        X(vkDestroyPipeline)                   \
        X(vkCreateDescriptorPool)              \
        X(vkDestroyDescriptorPool)             \
        X(vkAllocateDescriptorSets)            \
        X(vkUpdateDescriptorSets)              \
        X(vkCreateCommandPool)                 \
        X(vkDestroyCommandPool)                \
        X(vkAllocateCommandBuffers)            \
        X(vkBeginCommandBuffer)                \
        X(vkEndCommandBuffer)                  \
        X(vkCmdBindPipeline)                   \
        X(vkCmdBindDescriptorSets)             \
        X(vkCmdPushConstants)                  \
        X(vkCmdDispatch)                       \
        X(vkCmdPipelineBarrier)                \
        X(vkCmdResetQueryPool)                 \
        X(vkCmdWriteTimestamp)                 \
        X(vkCreateQueryPool)                   \
        X(vkDestroyQueryPool)                  \
        X(vkGetQueryPoolResults)               \
        X(vkCreateFence)                       \
        X(vkDestroyFence)                      \
        X(vkResetFences)                       \
        X(vkWaitForFences)                     \
        X(vkQueueSubmit)

#define KICKCAM_VULKAN_MEMBER(name) PFN_##name name{};

namespace kickcam::processing
{
    namespace
    {
        // As the shader: the pixels of a workgroup, its flags.
        constexpr uint32_t TILE_WIDTH = 32;
        constexpr uint32_t TILE_HEIGHT = 16;
        constexpr uint32_t GRADIENTS = 1;
        constexpr uint32_t DIRECT = 2;
        constexpr uint32_t MIXING = 4;
        constexpr uint32_t REVERSE_X = 8;
        constexpr uint32_t REVERSE_Y = 16;
        constexpr uint32_t BGR = 32;
        constexpr uint32_t TABLES = 64;

        // The shader's push constants, member for member.
        struct Constants
        {
            uint32_t width;
            uint32_t height;
            uint32_t stride;
            uint32_t source_offset;
            uint32_t target_offset;
            uint32_t depth;
            uint32_t mask;
            uint32_t red_x;
            uint32_t red_y;
            int32_t black;
            int32_t white;
            std::array<float, 3> factors;
            std::array<int32_t, 9> matrix;
            uint32_t curve;
            uint32_t flags;
            uint32_t up;
            uint32_t down;
            int32_t right;
        };
        static_assert(sizeof(Constants) <= 128, "Vulkan guarantees 128 bytes of push constants");

        struct Functions
        {
            KICKCAM_VULKAN_INSTANCE_FUNCTIONS(KICKCAM_VULKAN_MEMBER)
            KICKCAM_VULKAN_DEVICE_FUNCTIONS(KICKCAM_VULKAN_MEMBER)
            PFN_vkGetMemoryHostPointerPropertiesEXT vkGetMemoryHostPointerPropertiesEXT{};
        };

        struct Buffer
        {
            VkBuffer buffer{};
            VkDeviceMemory memory{};
            VkDeviceSize size{};
            uint8_t* data{}; // where the host reaches it
        };

        struct Pinned
        {
            std::span<uint8_t> span; // as the caller gave it
            Buffer buffer;           // over the pages it spans
        };

        std::unexpected<std::error_code> failure(VkResult result)
        {
            switch (result)
            {
                case VK_ERROR_OUT_OF_HOST_MEMORY:
                case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                {
                    return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
                }
                case VK_ERROR_INITIALIZATION_FAILED:
                case VK_ERROR_INCOMPATIBLE_DRIVER:
                {
                    return make_unexpected(Errc::not_available);
                }
                case VK_ERROR_INVALID_EXTERNAL_HANDLE:
                {
                    return make_unexpected(Errc::not_implemented);
                }
                case VK_ERROR_DEVICE_LOST:
                {
                    return make_unexpected(Errc::device_lost);
                }
                default:
                {
                    return make_unexpected(Errc::device_error);
                }
            }
        }

        template<typename Function>
        void load(Function& function, PFN_vkVoidFunction address, bool& complete)
        {
            function = reinterpret_cast<Function>(address);
            complete = complete and function != nullptr;
        }

        // Lower is preferred.
        int rank(VkPhysicalDeviceType type)
        {
            switch (type)
            {
                case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   { return 0; }
                case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: { return 1; }
                case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    { return 2; }
                case VK_PHYSICAL_DEVICE_TYPE_CPU:            { return 4; }
                default:                                     { return 3; }
            }
        }

        nanoseconds since(steady_clock::time_point start)
        {
            return duration_cast<nanoseconds>(steady_clock::now() - start);
        }
    }

    struct VulkanDemosaic::Context
    {
        Context() = default;
        Context(Context const&) = delete;
        Context& operator=(Context const&) = delete;
        ~Context();

        result<void> open_instance();
        result<std::vector<VkPhysicalDevice>> physical_devices();
        result<void> open_device(VkPhysicalDevice physical, uint32_t family, uint32_t timestamp_bits);
        result<void> create_buffer(VkDeviceSize size, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred,
                                   Buffer& buffer, void* host = nullptr, uint32_t types = ~0u);
        result<void> create_pipeline();
        void release(Buffer& buffer);
        Pinned const* find(uint8_t const* data, std::size_t size) const;

        void* library{};
        Functions vk{};
        VkInstance instance{};
        VkPhysicalDeviceMemoryProperties memory{};
        std::string name;
        VkDevice device{};
        VkQueue queue{};
        VkDeviceSize import_alignment{}; // 0 without VK_EXT_external_memory_host
        VkPhysicalDeviceLimits limits{};
        double tick{};                   // nanoseconds per timestamp tick, 0 without timestamps
        uint64_t tick_mask{};
        uint32_t max_width{};
        uint32_t max_height{};

        Buffer source;
        Buffer target;
        Buffer curves;
        std::vector<Pinned> pinned;

        VkDescriptorSetLayout set_layout{};
        VkPipelineLayout pipeline_layout{};
        VkPipeline pipeline{};
        VkDescriptorPool descriptor_pool{};
        VkDescriptorSet set{};
        VkCommandPool command_pool{};
        VkCommandBuffer commands{};
        VkQueryPool queries{};
        VkFence fence{};

        bool busy{};
        std::span<uint8_t> out; // where a staged image goes, empty when the target is pinned
        Completion completion{};
    };

    VulkanDemosaic::Context::~Context()
    {
        if (device)
        {
            vk.vkDeviceWaitIdle(device);
            for (Pinned& entry : pinned)
            {
                release(entry.buffer);
            }
            release(source);
            release(target);
            release(curves);
            vk.vkDestroyFence(device, fence, nullptr);
            vk.vkDestroyQueryPool(device, queries, nullptr);
            vk.vkDestroyCommandPool(device, command_pool, nullptr);
            vk.vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
            vk.vkDestroyPipeline(device, pipeline, nullptr);
            vk.vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
            vk.vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
            vk.vkDestroyDevice(device, nullptr);
        }
        if (instance)
        {
            vk.vkDestroyInstance(instance, nullptr);
        }
        if (library)
        {
            ::dlclose(library);
        }
    }

    result<void> VulkanDemosaic::Context::open_instance()
    {
        library = ::dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (not library)
        {
            return make_unexpected(Errc::not_available);
        }
        auto const get_instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(::dlsym(library, "vkGetInstanceProcAddr"));
        if (not get_instance_proc)
        {
            return make_unexpected(Errc::not_available);
        }
        auto const create_instance = reinterpret_cast<PFN_vkCreateInstance>(get_instance_proc(nullptr, "vkCreateInstance"));
        if (not create_instance)
        {
            return make_unexpected(Errc::not_available);
        }

        VkApplicationInfo application{};
        application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        application.pEngineName = "kickcam";
        application.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo = &application;
        if (VkResult const created = create_instance(&info, nullptr, &instance); created != VK_SUCCESS)
        {
            instance = VK_NULL_HANDLE;
            return failure(created);
        }

        bool complete = true;
#define KICKCAM_VULKAN_LOAD(name) load(vk.name, get_instance_proc(instance, #name), complete);
        KICKCAM_VULKAN_INSTANCE_FUNCTIONS(KICKCAM_VULKAN_LOAD)
#undef KICKCAM_VULKAN_LOAD
        if (not complete)
        {
            if (vk.vkDestroyInstance)
            {
                vk.vkDestroyInstance(instance, nullptr);
            }
            instance = VK_NULL_HANDLE;
            return make_unexpected(Errc::not_available);
        }
        return {};
    }

    result<std::vector<VkPhysicalDevice>> VulkanDemosaic::Context::physical_devices()
    {
        uint32_t count = 0;
        if (VkResult const listed = vk.vkEnumeratePhysicalDevices(instance, &count, nullptr); listed != VK_SUCCESS)
        {
            return failure(listed);
        }
        std::vector<VkPhysicalDevice> devices(count);
        if (VkResult const listed = vk.vkEnumeratePhysicalDevices(instance, &count, devices.data()); listed < VK_SUCCESS)
        {
            return failure(listed);
        }
        devices.resize(count);
        return devices;
    }

    result<void> VulkanDemosaic::Context::open_device(VkPhysicalDevice physical, uint32_t family, uint32_t timestamp_bits)
    {
        VkPhysicalDeviceProperties properties{};
        vk.vkGetPhysicalDeviceProperties(physical, &properties);
        vk.vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        name = properties.deviceName;
        limits = properties.limits;

        if (timestamp_bits > 0)
        {
            tick = properties.limits.timestampPeriod;
            tick_mask = ~uint64_t{0};
            if (timestamp_bits < 64)
            {
                tick_mask = (uint64_t{1} << timestamp_bits) - 1;
            }
        }

        uint32_t count = 0;
        if (VkResult const listed = vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr); listed != VK_SUCCESS)
        {
            return failure(listed);
        }
        std::vector<VkExtensionProperties> extensions(count);
        if (VkResult const listed = vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
            listed != VK_SUCCESS)
        {
            return failure(listed);
        }
        bool const host_import = std::ranges::any_of(extensions, [](VkExtensionProperties const& extension)
        {
            return std::strcmp(extension.extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) == 0;
        });
        if (host_import)
        {
            VkPhysicalDeviceExternalMemoryHostPropertiesEXT host{};
            host.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT;
            VkPhysicalDeviceProperties2 properties2{};
            properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            properties2.pNext = &host;
            vk.vkGetPhysicalDeviceProperties2(physical, &properties2);
            import_alignment = host.minImportedHostPointerAlignment;
        }

        float const priority = 1.0f;
        VkDeviceQueueCreateInfo queue_info{};
        queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_info.queueFamilyIndex = family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        char const* const extension = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
        VkPhysicalDevice16BitStorageFeatures storage{};
        storage.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
        storage.storageBuffer16BitAccess = VK_TRUE;
        VkDeviceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.pNext = &storage;
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue_info;
        if (host_import)
        {
            info.enabledExtensionCount = 1;
            info.ppEnabledExtensionNames = &extension;
        }
        if (VkResult const created = vk.vkCreateDevice(physical, &info, nullptr, &device); created != VK_SUCCESS)
        {
            device = VK_NULL_HANDLE;
            return failure(created);
        }

        bool complete = true;
#define KICKCAM_VULKAN_LOAD(name) load(vk.name, vk.vkGetDeviceProcAddr(device, #name), complete);
        KICKCAM_VULKAN_DEVICE_FUNCTIONS(KICKCAM_VULKAN_LOAD)
        if (host_import)
        {
            KICKCAM_VULKAN_LOAD(vkGetMemoryHostPointerPropertiesEXT)
        }
#undef KICKCAM_VULKAN_LOAD
        if (not complete)
        {
            auto const destroy = reinterpret_cast<PFN_vkDestroyDevice>(vk.vkGetDeviceProcAddr(device, "vkDestroyDevice"));
            if (destroy)
            {
                destroy(device, nullptr);
            }
            device = VK_NULL_HANDLE;
            return make_unexpected(Errc::not_available);
        }
        vk.vkGetDeviceQueue(device, family, 0, &queue);
        return {};
    }

    // Memory of a type with `required` and `preferred`, else with `required`. With `host`, imports the pages there
    // instead, with one of the memory types in `types`.
    result<void> VulkanDemosaic::Context::create_buffer(VkDeviceSize size, VkMemoryPropertyFlags required,
                                                        VkMemoryPropertyFlags preferred, Buffer& buffer, void* host,
                                                        uint32_t types)
    {
        if (size > limits.maxStorageBufferRange)
        {
            return make_unexpected(Errc::out_of_range);
        }
        VkExternalMemoryBufferCreateInfo external{};
        external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
        external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkImportMemoryHostPointerInfoEXT import{};
        import.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT;
        import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
        import.pHostPointer = host;
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        if (host)
        {
            info.pNext = &external;
            allocation.pNext = &import;
        }
        if (VkResult const created = vk.vkCreateBuffer(device, &info, nullptr, &buffer.buffer); created != VK_SUCCESS)
        {
            buffer.buffer = VK_NULL_HANDLE;
            return failure(created);
        }
        buffer.size = size;
        VkMemoryRequirements requirements{};
        vk.vkGetBufferMemoryRequirements(device, buffer.buffer, &requirements);
        // An import is the pages given, no more.
        if (host and requirements.size > size)
        {
            release(buffer);
            return make_unexpected(Errc::not_implemented);
        }

        uint32_t type = memory.memoryTypeCount;
        for (VkMemoryPropertyFlags const wanted : {required | preferred, required})
        {
            for (uint32_t i = 0; i < memory.memoryTypeCount and type == memory.memoryTypeCount; ++i)
            {
                bool const allowed = (requirements.memoryTypeBits & types & (1u << i)) != 0;
                if (allowed and (memory.memoryTypes[i].propertyFlags & wanted) == wanted)
                {
                    type = i;
                }
            }
        }
        if (type == memory.memoryTypeCount)
        {
            release(buffer);
            return make_unexpected(Errc::not_implemented);
        }

        allocation.allocationSize = std::max(requirements.size, size);
        allocation.memoryTypeIndex = type;
        if (VkResult const allocated = vk.vkAllocateMemory(device, &allocation, nullptr, &buffer.memory); allocated != VK_SUCCESS)
        {
            buffer.memory = VK_NULL_HANDLE;
            release(buffer);
            return failure(allocated);
        }
        VkResult done = vk.vkBindBufferMemory(device, buffer.buffer, buffer.memory, 0);
        void* data = host;
        if (done == VK_SUCCESS and not host)
        {
            done = vk.vkMapMemory(device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &data);
        }
        if (done != VK_SUCCESS)
        {
            release(buffer);
            return failure(done);
        }
        buffer.data = static_cast<uint8_t*>(data);
        return {};
    }

    result<void> VulkanDemosaic::Context::create_pipeline()
    {
        std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
        {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo set_info{};
        set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        set_info.bindingCount = bindings.size();
        set_info.pBindings = bindings.data();
        if (VkResult const created = vk.vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set_layout); created != VK_SUCCESS)
        {
            set_layout = VK_NULL_HANDLE;
            return failure(created);
        }

        VkPushConstantRange constants{};
        constants.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        constants.size = sizeof(Constants);
        VkPipelineLayoutCreateInfo layout_info{};
        layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout_info.setLayoutCount = 1;
        layout_info.pSetLayouts = &set_layout;
        layout_info.pushConstantRangeCount = 1;
        layout_info.pPushConstantRanges = &constants;
        if (VkResult const created = vk.vkCreatePipelineLayout(device, &layout_info, nullptr, &pipeline_layout); created != VK_SUCCESS)
        {
            pipeline_layout = VK_NULL_HANDLE;
            return failure(created);
        }

        VkShaderModuleCreateInfo module_info{};
        module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        module_info.codeSize = sizeof(DEMOSAIC_SPIRV);
        module_info.pCode = DEMOSAIC_SPIRV;
        VkShaderModule module{};
        if (VkResult const created = vk.vkCreateShaderModule(device, &module_info, nullptr, &module); created != VK_SUCCESS)
        {
            return failure(created);
        }
        VkComputePipelineCreateInfo pipeline_info{};
        pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline_info.stage.module = module;
        pipeline_info.stage.pName = "main";
        pipeline_info.layout = pipeline_layout;
        VkResult const created = vk.vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
        vk.vkDestroyShaderModule(device, module, nullptr);
        if (created != VK_SUCCESS)
        {
            pipeline = VK_NULL_HANDLE;
            return failure(created);
        }
        return {};
    }

    void VulkanDemosaic::Context::release(Buffer& buffer)
    {
        vk.vkDestroyBuffer(device, buffer.buffer, nullptr);
        vk.vkFreeMemory(device, buffer.memory, nullptr);
        buffer = {};
    }

    Pinned const* VulkanDemosaic::Context::find(uint8_t const* data, std::size_t size) const
    {
        for (Pinned const& entry : pinned)
        {
            if (data >= entry.span.data() and data + size <= entry.span.data() + entry.span.size())
            {
                return &entry;
            }
        }
        return nullptr;
    }

    result<std::vector<std::string>> VulkanDemosaic::devices()
    {
        // A Context only for its instance: no device is opened.
        auto context = std::make_unique<Context>();
        if (auto opened = context->open_instance(); not opened)
        {
            return std::unexpected(opened.error());
        }
        auto devices = context->physical_devices();
        if (not devices)
        {
            return std::unexpected(devices.error());
        }
        std::vector<std::string> names;
        for (VkPhysicalDevice device : *devices)
        {
            VkPhysicalDeviceProperties properties{};
            context->vk.vkGetPhysicalDeviceProperties(device, &properties);
            names.emplace_back(properties.deviceName);
        }
        return names;
    }

    result<VulkanDemosaic> VulkanDemosaic::create(uint32_t max_width, uint32_t max_height, std::optional<std::size_t> device)
    {
        assert(max_width > 0 and max_height > 0);
        auto context = std::make_unique<Context>();
        Context& c = *context;
        if (auto opened = c.open_instance(); not opened)
        {
            return std::unexpected(opened.error());
        }
        auto devices = c.physical_devices();
        if (not devices)
        {
            return std::unexpected(devices.error());
        }
        if (device and *device >= devices->size())
        {
            return make_unexpected(Errc::out_of_range);
        }

        // A device needs Vulkan 1.1, 16-bit stores to storage buffers and a compute queue.
        VkPhysicalDevice chosen = VK_NULL_HANDLE;
        uint32_t chosen_family = 0;
        uint32_t timestamp_bits = 0;
        int best = 0;
        for (std::size_t i = 0; i < devices->size(); ++i)
        {
            if (device and *device != i)
            {
                continue;
            }
            VkPhysicalDeviceProperties properties{};
            c.vk.vkGetPhysicalDeviceProperties((*devices)[i], &properties);
            if (properties.apiVersion < VK_API_VERSION_1_1)
            {
                continue;
            }
            VkPhysicalDevice16BitStorageFeatures storage{};
            storage.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
            VkPhysicalDeviceFeatures2 features{};
            features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            features.pNext = &storage;
            c.vk.vkGetPhysicalDeviceFeatures2((*devices)[i], &features);
            if (not storage.storageBuffer16BitAccess)
            {
                continue;
            }
            uint32_t count = 0;
            c.vk.vkGetPhysicalDeviceQueueFamilyProperties((*devices)[i], &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            c.vk.vkGetPhysicalDeviceQueueFamilyProperties((*devices)[i], &count, families.data());
            auto const compute = std::ranges::find_if(families, [](VkQueueFamilyProperties const& family)
            {
                return (family.queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
            });
            if (compute == families.end())
            {
                continue;
            }
            int const preference = rank(properties.deviceType);
            if (chosen == VK_NULL_HANDLE or preference < best)
            {
                chosen = (*devices)[i];
                chosen_family = static_cast<uint32_t>(compute - families.begin());
                timestamp_bits = compute->timestampValidBits;
                best = preference;
            }
        }
        if (chosen == VK_NULL_HANDLE)
        {
            return make_unexpected(Errc::not_available);
        }
        if (auto opened = c.open_device(chosen, chosen_family, timestamp_bits); not opened)
        {
            return std::unexpected(opened.error());
        }

        if ((uint64_t{max_width} + TILE_WIDTH - 1) / TILE_WIDTH > c.limits.maxComputeWorkGroupCount[0]
            or (uint64_t{max_height} + TILE_HEIGHT - 1) / TILE_HEIGHT > c.limits.maxComputeWorkGroupCount[1])
        {
            return make_unexpected(Errc::out_of_range);
        }
        c.max_width = max_width;
        c.max_height = max_height;
        VkDeviceSize const pixels = VkDeviceSize{max_width} * max_height;
        VkMemoryPropertyFlags const visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        // The host writes the source and the curves in order, but reads the target back: cached memory there.
        if (auto created = c.create_buffer((2 * pixels + 3) / 4 * 4, visible, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, c.source); not created)
        {
            return std::unexpected(created.error());
        }
        if (auto created = c.create_buffer((3 * pixels + 3) / 4 * 4, visible, VK_MEMORY_PROPERTY_HOST_CACHED_BIT, c.target); not created)
        {
            return std::unexpected(created.error());
        }
        if (auto created = c.create_buffer(2 * (ONE + 1) * sizeof(uint32_t), visible, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, c.curves);
            not created)
        {
            return std::unexpected(created.error());
        }
        uint32_t* const codes = reinterpret_cast<uint32_t*>(c.curves.data);
        std::ranges::copy(tabulate(Curve::linear), codes);
        std::ranges::copy(tabulate(Curve::srgb), codes + ONE + 1);

        if (auto created = c.create_pipeline(); not created)
        {
            return std::unexpected(created.error());
        }

        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        pool_size.descriptorCount = 3;
        VkDescriptorPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = 1;
        pool_info.pPoolSizes = &pool_size;
        if (VkResult const created = c.vk.vkCreateDescriptorPool(c.device, &pool_info, nullptr, &c.descriptor_pool); created != VK_SUCCESS)
        {
            c.descriptor_pool = VK_NULL_HANDLE;
            return failure(created);
        }
        VkDescriptorSetAllocateInfo set_info{};
        set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        set_info.descriptorPool = c.descriptor_pool;
        set_info.descriptorSetCount = 1;
        set_info.pSetLayouts = &c.set_layout;
        if (VkResult const allocated = c.vk.vkAllocateDescriptorSets(c.device, &set_info, &c.set); allocated != VK_SUCCESS)
        {
            return failure(allocated);
        }

        VkCommandPoolCreateInfo command_pool_info{};
        command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        command_pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        command_pool_info.queueFamilyIndex = chosen_family;
        if (VkResult const created = c.vk.vkCreateCommandPool(c.device, &command_pool_info, nullptr, &c.command_pool);
            created != VK_SUCCESS)
        {
            c.command_pool = VK_NULL_HANDLE;
            return failure(created);
        }
        VkCommandBufferAllocateInfo commands_info{};
        commands_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        commands_info.commandPool = c.command_pool;
        commands_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commands_info.commandBufferCount = 1;
        if (VkResult const allocated = c.vk.vkAllocateCommandBuffers(c.device, &commands_info, &c.commands); allocated != VK_SUCCESS)
        {
            return failure(allocated);
        }

        if (c.tick > 0.0)
        {
            VkQueryPoolCreateInfo query_info{};
            query_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            query_info.queryCount = 2;
            if (VkResult const created = c.vk.vkCreateQueryPool(c.device, &query_info, nullptr, &c.queries); created != VK_SUCCESS)
            {
                c.queries = VK_NULL_HANDLE;
                return failure(created);
            }
        }

        VkFenceCreateInfo fence_info{};
        fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (VkResult const created = c.vk.vkCreateFence(c.device, &fence_info, nullptr, &c.fence); created != VK_SUCCESS)
        {
            c.fence = VK_NULL_HANDLE;
            return failure(created);
        }
        return VulkanDemosaic{std::move(context)};
    }

    VulkanDemosaic::VulkanDemosaic(std::unique_ptr<Context> context)
        : context_{std::move(context)}
    {
    }

    VulkanDemosaic::VulkanDemosaic(VulkanDemosaic&& other) noexcept = default;
    VulkanDemosaic& VulkanDemosaic::operator=(VulkanDemosaic&& other) noexcept = default;
    VulkanDemosaic::~VulkanDemosaic() = default;

    std::string_view VulkanDemosaic::device() const
    {
        return context_->name;
    }

    result<void> VulkanDemosaic::pin(std::span<uint8_t> buffer)
    {
        assert(not buffer.empty());
        Context& c = *context_;
        if (c.import_alignment == 0)
        {
            return make_unexpected(Errc::not_implemented);
        }
        // Imports take whole pages: the ones the buffer spans are mapped, whatever else they hold.
        uintptr_t const start = reinterpret_cast<uintptr_t>(buffer.data());
        uintptr_t const base = start / c.import_alignment * c.import_alignment;
        uintptr_t const end = (start + buffer.size() + c.import_alignment - 1) / c.import_alignment * c.import_alignment;
        VkMemoryHostPointerPropertiesEXT host{};
        host.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT;
        void* const pages = reinterpret_cast<void*>(base);
        VkResult const known = c.vk.vkGetMemoryHostPointerPropertiesEXT(c.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                                                         pages, &host);
        if (known != VK_SUCCESS)
        {
            return failure(known);
        }

        // Coherent, so that what the host wrote before submit reaches the shader without a flush.
        Pinned entry{buffer, {}};
        if (auto created = c.create_buffer(end - base, VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0, entry.buffer, pages, host.memoryTypeBits);
            not created)
        {
            return created;
        }
        c.pinned.push_back(entry);
        return {};
    }

    void VulkanDemosaic::unpin(std::span<uint8_t> buffer)
    {
        Context& c = *context_;
        assert(not c.busy);
        auto const entry = std::ranges::find_if(c.pinned, [&](Pinned const& pinned)
        {
            return pinned.span.data() == buffer.data() and pinned.span.size() == buffer.size();
        });
        assert(entry != c.pinned.end());
        c.release(entry->buffer);
        c.pinned.erase(entry);
    }

    result<void> VulkanDemosaic::submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        Context& c = *context_;
        assert(not c.busy);

        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout != Layout::bayer)
        {
            return make_unexpected(Errc::not_implemented);
        }
        uint32_t const width = frame.width;
        uint32_t const height = frame.height;
        if (width % 2 != 0 or width < 4 or width > c.max_width or height < 3 or height > c.max_height
            or out.size() / 3 / width < height)
        {
            return make_unexpected(Errc::out_of_range);
        }
        std::size_t const line = line_bytes(*format, width);
        std::size_t const stride = line + frame.padding_x;
        std::size_t const bytes = stride * (height - 1) + line;
        std::size_t const image = std::size_t{width} * height * 3;
        uint8_t const* const payload = frame.buffer.data();
        Pinned const* const pinned_source = c.find(payload, bytes);
        Pinned const* pinned_target = c.find(out.data(), image);
        if (reinterpret_cast<uintptr_t>(out.data()) % 2 != 0)
        {
            pinned_target = nullptr;
        }
        if (not pinned_source and bytes > c.source.size)
        {
            return make_unexpected(Errc::out_of_range);
        }

        Constants k{};
        k.width = width;
        k.height = height;
        k.stride = static_cast<uint32_t>(stride);
        k.depth = 1;
        if (format->depth == Depth::bits8)
        {
            k.depth = 0;
        }
        else if (format->depth == Depth::packed12)
        {
            k.depth = 2;
        }
        k.mask = full_scale(format->depth);
        k.red_x = static_cast<uint32_t>(format->red_x);
        k.red_y = static_cast<uint32_t>(format->red_y);
        Scaling const scaling = scaling_of(settings, format->depth);
        k.black = scaling.black;
        k.white = scaling.white;
        k.factors = scaling.factors;
        std::ranges::copy(scaling.matrix, k.matrix.begin());
        k.up = scaling.up;
        k.down = scaling.down;
        k.right = scaling.right;
        // The CPU plan's paths: the fast quality without a matrix interpolates 12-bit indices and applies black, gains
        // and the curve after; the proper quality without a matrix and with the linear curve writes codes directly.
        bool const mixing = settings.matrix != IDENTITY;
        if (mixing)
        {
            k.flags |= MIXING;
        }
        if (settings.quality == Quality::proper)
        {
            k.flags |= GRADIENTS;
            if (not mixing and settings.curve == Curve::linear)
            {
                k.flags |= DIRECT;
            }
        }
        else if (not mixing)
        {
            k.flags |= TABLES;
        }
        if (settings.curve == Curve::srgb)
        {
            k.curve = ONE + 1;
        }
        if (settings.reverse_x)
        {
            k.flags |= REVERSE_X;
        }
        if (settings.reverse_y)
        {
            k.flags |= REVERSE_Y;
        }
        if (settings.pixel_format == pfnc::BGR8)
        {
            k.flags |= BGR;
        }

        Completion completion{};
        Buffer const* source = &c.source;
        if (pinned_source)
        {
            source = &pinned_source->buffer;
            k.source_offset = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(payload) - reinterpret_cast<uintptr_t>(source->data));
            completion.source_pinned = true;
        }
        else
        {
            auto const start = steady_clock::now();
            std::memcpy(c.source.data, payload, bytes);
            completion.upload = since(start);
        }
        Buffer const* target = &c.target;
        c.out = out.first(image);
        if (pinned_target)
        {
            target = &pinned_target->buffer;
            k.target_offset = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(out.data()) - reinterpret_cast<uintptr_t>(target->data)) / 2);
            completion.target_pinned = true;
            c.out = {};
        }

        std::array<VkDescriptorBufferInfo, 3> buffers{};
        buffers[0] = {source->buffer, 0, VK_WHOLE_SIZE};
        buffers[1] = {target->buffer, 0, VK_WHOLE_SIZE};
        buffers[2] = {c.curves.buffer, 0, VK_WHOLE_SIZE};
        std::array<VkWriteDescriptorSet, 3> writes{};
        for (uint32_t i = 0; i < writes.size(); ++i)
        {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = c.set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &buffers[i];
        }
        c.vk.vkUpdateDescriptorSets(c.device, writes.size(), writes.data(), 0, nullptr);

        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (VkResult const begun = c.vk.vkBeginCommandBuffer(c.commands, &begin); begun != VK_SUCCESS)
        {
            return failure(begun);
        }
        if (c.queries)
        {
            c.vk.vkCmdResetQueryPool(c.commands, c.queries, 0, 2);
            c.vk.vkCmdWriteTimestamp(c.commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, c.queries, 0);
        }
        c.vk.vkCmdBindPipeline(c.commands, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipeline);
        c.vk.vkCmdBindDescriptorSets(c.commands, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipeline_layout, 0, 1, &c.set, 0, nullptr);
        c.vk.vkCmdPushConstants(c.commands, c.pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(k), &k);
        c.vk.vkCmdDispatch(c.commands, (width + TILE_WIDTH - 1) / TILE_WIDTH, (height + TILE_HEIGHT - 1) / TILE_HEIGHT, 1);
        if (c.queries)
        {
            c.vk.vkCmdWriteTimestamp(c.commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, c.queries, 1);
        }
        VkMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        c.vk.vkCmdPipelineBarrier(c.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
                                  nullptr, 0, nullptr);
        if (VkResult const ended = c.vk.vkEndCommandBuffer(c.commands); ended != VK_SUCCESS)
        {
            return failure(ended);
        }

        if (VkResult const reset = c.vk.vkResetFences(c.device, 1, &c.fence); reset != VK_SUCCESS)
        {
            return failure(reset);
        }
        VkSubmitInfo submission{};
        submission.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submission.commandBufferCount = 1;
        submission.pCommandBuffers = &c.commands;
        if (VkResult const submitted = c.vk.vkQueueSubmit(c.queue, 1, &submission, c.fence); submitted != VK_SUCCESS)
        {
            return failure(submitted);
        }
        c.busy = true;
        c.completion = completion;
        return {};
    }

    result<Completion> VulkanDemosaic::wait(nanoseconds timeout)
    {
        Context& c = *context_;
        assert(c.busy);
        uint64_t const limit = static_cast<uint64_t>(std::max(timeout.count(), int64_t{0}));
        VkResult const waited = c.vk.vkWaitForFences(c.device, 1, &c.fence, VK_TRUE, limit);
        if (waited == VK_TIMEOUT)
        {
            return make_unexpected(Errc::timeout);
        }
        if (waited != VK_SUCCESS)
        {
            return failure(waited);
        }
        c.busy = false;

        Completion completion = c.completion;
        if (c.queries)
        {
            std::array<uint64_t, 2> ticks{};
            VkResult const got = c.vk.vkGetQueryPoolResults(c.device, c.queries, 0, 2, sizeof(ticks), ticks.data(), sizeof(uint64_t),
                                                            VK_QUERY_RESULT_64_BIT);
            if (got == VK_SUCCESS)
            {
                double const elapsed = static_cast<double>((ticks[1] - ticks[0]) & c.tick_mask) * c.tick;
                completion.dispatch = nanoseconds{std::llround(elapsed)};
            }
        }
        if (not c.out.empty())
        {
            auto const start = steady_clock::now();
            std::memcpy(c.out.data(), c.target.data, c.out.size());
            completion.readback = since(start);
        }
        return completion;
    }

    result<void> VulkanDemosaic::convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        if (auto submitted = submit(frame, settings, out); not submitted)
        {
            return submitted;
        }
        auto completed = wait(nanoseconds::max());
        if (not completed)
        {
            return std::unexpected(completed.error());
        }
        return {};
    }
}
