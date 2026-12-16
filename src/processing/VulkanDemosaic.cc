#include "kickcam/processing/VulkanDemosaic.h"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <tuple>
#include <utility>

#define VK_NO_PROTOTYPES
#define VULKAN_HPP_NO_EXCEPTIONS
#define VULKAN_HPP_USE_STD_EXPECTED
#define VULKAN_HPP_NO_CONSTRUCTORS
#define VULKAN_HPP_NO_DEFAULT_DISPATCHER
#define VULKAN_HPP_NO_SMART_HANDLE
#define VULKAN_HPP_NO_TO_STRING
#define VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL 0
// Vulkan-Hpp otherwise asserts on failed VkResult values in debug builds before they can be returned.
#define VULKAN_HPP_ASSERT_ON_RESULT(condition)
#include <vulkan/vulkan_raii.hpp>

#include "kickcam/processing/Format.h"
#include "processing/Scaling.h"

#include "bayer422.spv.h"
#include "bayer422_malvar.spv.h"
#include "demosaic.spv.h"
#include "demosaic_probes.spv.h"
#include "demosaic_walker.spv.h"

namespace kickcam::processing
{
    namespace
    {
        constexpr uint32_t TILE_WIDTH = 32;
        constexpr uint32_t TILE_HEIGHT = 16;
        constexpr uint32_t DIRECT = 1;
        constexpr uint32_t MIXING = 2;
        constexpr uint32_t REVERSE_X = 4;
        constexpr uint32_t REVERSE_Y = 8;
        constexpr uint32_t HALF_GREENS = 16;
        constexpr uint32_t GBTF_TILE = 32;
        // gbtf's walker, as the shader's COLUMNS, SEGMENT, LANES and SLOTS: strips of 32 invocations output 48 columns,
        // WALKER_ROWS strips side by side per workgroup, down segments of 32 rows; 10 ring words per invocation.
        constexpr uint32_t WALKER_COLUMNS = 48;
        constexpr uint32_t WALKER_SEGMENT = 32;
        constexpr uint32_t WALKER_ROWS = 2;
        constexpr uint32_t WALKER_LANES = 32;
        constexpr uint32_t WALKER_SLOTS = 10;
        // The guided filter's walker after gbtf and mlri, as the shader's GUIDED_SEGMENT: GUIDED_ROWS strips of 64
        // columns per workgroup, which output 64 - 4 * radius of them, down segments of GUIDED_SEGMENT rows. One strip
        // measured fastest on RDNA 3.5, whose 64-wide subgroups then shuffle within 32 invocations.
        constexpr uint32_t GUIDED_SEGMENT = 64;
        constexpr uint32_t GUIDED_ROWS = 1;

        // The shader's specialisations for Bayer input, for each false colour filter.
        enum class Kind
        {
            malvar,
            gbtf,
            mlri,
            greens,           // mlri's first dispatch, the same for every filter
            gbtf_differences, // with a false colour filter, gbtf's and mlri's dispatches before the filter's
            mlri_differences,
            malvar_differences, // with the guided filter's walker, malvar's dispatch before it
            filter,           // a false colour filter after gbtf or mlri
        };
        constexpr std::size_t KINDS = 3;
        // None, the median, guided over 5 x 5 then 3 x 3 windows.
        constexpr std::size_t MEDIAN = 1;
        constexpr std::size_t GUIDED = 2;
        constexpr std::size_t GUIDED_THREE = 3;
        constexpr std::size_t FILTERS = 4;
        // Before the first dispatch, after mlri's greens, before the last dispatch, after it.
        constexpr uint32_t QUERIES = 4;

        struct Specialisation
        {
            uint32_t rows;   // invocations per workgroup column
            vk::Bool32 gbtf;
            int32_t shared;  // ints of shared memory
            vk::Bool32 median;
            vk::Bool32 mlri;
            vk::Bool32 greens;
            vk::Bool32 filter;
            vk::Bool32 guided;
            vk::Bool32 differences;
            vk::Bool32 copy;
            int32_t radius;
            vk::Bool32 shuffles;
            vk::Bool32 linear;
        };

        bool guided(std::size_t filter)
        {
            return filter == GUIDED or filter == GUIDED_THREE;
        }

        // The guided filter's windows' radius, the shader's GUIDED_RADIUS.
        int32_t radius_of(std::size_t filter)
        {
            if (filter == GUIDED_THREE)
            {
                return 1;
            }
            return 2;
        }

        // Pixels of green and colour differences past the tile, the shader's MARGIN.
        int32_t margin_of(std::size_t filter)
        {
            if (guided(filter))
            {
                return 2 * radius_of(filter);
            }
            return static_cast<int32_t>(filter);
        }

        // Malvar without a filter or with a guided filter converts 32 x 16 tiles, which measured faster there; the rest
        // 32 x 32 tiles.
        uint32_t tile_height_of(Kind kind, std::size_t filter)
        {
            if ((kind == Kind::malvar or kind == Kind::malvar_differences) and (filter == 0 or guided(filter)))
            {
                return TILE_HEIGHT;
            }
            return GBTF_TILE;
        }

        // Ints of shared memory, as the shader lays them out.
        int32_t shared_size(Kind kind, std::size_t filter, uint32_t tile_rows)
        {
            int32_t const tile_height = static_cast<int32_t>(tile_rows);
            int32_t const tile_width = static_cast<int32_t>(TILE_WIDTH);
            int32_t const margin = margin_of(filter);
            if (kind == Kind::mlri or kind == Kind::mlri_differences)
            {
                int32_t const samples = tile_width + 2 * 7;
                int32_t const fits = tile_width + 2 * 3;
                int32_t const laplacians = tile_width / 2 + 5;
                return samples * samples + tile_width * tile_width + 2 * fits * fits + laplacians * laplacians;
            }
            if (kind == Kind::greens)
            {
                int32_t const samples = tile_width + 2 * 7;
                int32_t const gradients = tile_width + 2 * 4;
                return samples * samples / 2 + tile_width * tile_width / 2 + gradients * gradients;
            }
            int32_t const span = (tile_width + 2 * margin + 4) * (tile_height + 2 * margin + 4);
            if (margin == 0)
            {
                return span;
            }
            int32_t const area = (tile_width + 2 * margin) * (tile_height + 2 * margin);
            return span + area;
        }

        // The shader expects srgb_tables() first, encode then decode in 16 bits, then the curves, linear then sRGB,
        // each at every gamma of the grid, then the three forward colour transforms and their inverses.
        constexpr uint32_t SRGB_TABLES = ONE + 1;
        constexpr uint32_t TRANSFORMS = SRGB_TABLES + 2 * GAMMAS * (ONE + 1);

        uint32_t curve_index(Curve curve, std::size_t gamma)
        {
            std::size_t table = gamma;
            if (curve == Curve::srgb)
            {
                table += GAMMAS;
            }
            return static_cast<uint32_t>(SRGB_TABLES + table * (ONE + 1));
        }
        constexpr uint32_t TRANSFORM_SIZE = 12;
        constexpr std::array<Encoding, 3> ENCODINGS{Encoding::jfif, Encoding::bt601, Encoding::bt709};

        uint32_t transform_index(Encoding encoding, bool to_rgb)
        {
            uint32_t index = TRANSFORMS + TRANSFORM_SIZE * static_cast<uint32_t>(std::ranges::find(ENCODINGS, encoding) - ENCODINGS.begin());
            if (to_rgb)
            {
                index += TRANSFORM_SIZE * ENCODINGS.size();
            }
            return index;
        }

        // bayer422.comp: subgroups of 32 invocations walk down bands of quad rows, 26 quad columns each, 16 side by side
        // per workgroup.
        constexpr uint32_t BAYER422_COLUMNS = 416;
        constexpr uint32_t BAYER422_LANES = 32;
        constexpr uint32_t BAYER422_INVOCATIONS = 512;

        // The lengths of the three tiers of bands, in 64ths of their sum: the fastest at 1632 x 1264 on Thor.
        constexpr std::array<uint32_t, 3> DIRECTIONAL_TIERS{32, 22, 10};
        constexpr std::array<uint32_t, 3> MALVAR_TIERS{24, 22, 18};

        // Must match bayer422.comp's specialisation constants.
        struct Bayer422Specialisation
        {
            uint32_t row_bytes;
            vk::Bool32 a_red;
            int32_t bands;
            std::array<int32_t, 3> segments;
            vk::Bool32 odd;
            vk::Bool32 mixing;
            uint32_t word_depth; // 0 for 12p
            vk::Bool32 chroma_median;

            bool operator==(Bayer422Specialisation const&) const = default;
        };

        struct Bayer422Pipeline
        {
            Bayer422Specialisation specialisation{};
            vk::raii::Pipeline pipeline{nullptr};
        };

        // Must match bayer422.comp's push constants.
        struct Bayer422Constants
        {
            vk::DeviceAddress source;
            vk::DeviceAddress target;
            uint32_t width;
            uint32_t height;
            uint32_t target_pitch; // 32-bit words
            std::array<float, 3> black;
            std::array<float, 3> factors;
            std::array<uint32_t, 9> matrix; // pairs of fp16 coefficients
        };
        static_assert(sizeof(Bayer422Constants) <= 128, "Vulkan guarantees 128 bytes of push constants");

        // Round to nearest even, for a magnitude below 65520.
        uint16_t half_of(double value)
        {
            uint16_t sign = 0;
            if (std::signbit(value))
            {
                sign = 0x8000;
            }
            double const magnitude = std::abs(value);
            if (magnitude < 0x1p-14)
            {
                return static_cast<uint16_t>(sign | static_cast<uint16_t>(std::nearbyint(magnitude * 0x1p24)));
            }
            int exponent = std::ilogb(magnitude);
            double mantissa = std::nearbyint(std::scalbn(magnitude, 10 - exponent));
            if (mantissa == 2048.0)
            {
                mantissa = 1024.0;
                ++exponent;
            }
            return static_cast<uint16_t>(sign | ((exponent + 15) << 10) | (static_cast<int>(mantissa) - 1024));
        }

        uint32_t halves(double low, double high)
        {
            return half_of(low) | (uint32_t{half_of(high)} << 16);
        }

        // bayer422.comp's coefficients for k.matrix, laid out as each kernel reads them: m row-major, a the colour at
        // the top left.
        std::array<uint32_t, 9> bayer422_matrix(Interpolation interpolation, std::array<double, 9> const& m, bool a_red)
        {
            std::size_t a = 2;
            if (a_red)
            {
                a = 0;
            }
            std::size_t const d = 2 - a;
            std::size_t const g = 1;
            auto at = [&](std::size_t row, std::size_t column) { return m[3 * row + column]; };
            if (interpolation == Interpolation::directional)
            {
                return {halves(at(a, a), at(d, d)), halves(at(a, d), at(d, a)), halves(at(a, g), at(d, g)),
                        halves(at(d, a), at(a, d)), halves(at(d, d), at(a, a)), halves(at(d, g), at(a, g)),
                        halves(at(g, a), at(g, d)), halves(at(g, d), at(g, a)), halves(at(g, g), at(g, g))};
            }
            // E rides on every sample of malvar_quad: bayer422.comp's.
            constexpr double E = 0.0002;
            auto sum = [&](std::size_t row) { return at(row, 0) + at(row, 1) + at(row, 2); };
            double const s = sum(g);
            return {halves(at(a, a), at(d, a)), halves(at(a, d), at(d, d)), halves(at(a, g), at(d, g)),
                    halves(E * (1.0 - sum(a)), E * (1.0 - sum(d))), halves(at(g, a), at(g, a)), halves(at(g, d), at(g, d)),
                    halves(at(g, g), at(g, g) - s), halves(E * (1.0 - s), E * (1.0 - s)), halves(s, s)};
        }

        // Per column of workgroups, one band of each tier per multiprocessor, as many as fit: the three resident on a
        // multiprocessor end together. The bands of a column cover the frame's quad rows, with a few to spare.
        Bayer422Specialisation bayer422_specialisation(std::array<uint32_t, 3> const& tiers, uint32_t row_bytes, bool a_red,
                                                       uint32_t width, uint32_t height, uint32_t sms, bool mixing)
        {
            uint32_t const columns = (width / 2 + BAYER422_COLUMNS - 1) / BAYER422_COLUMNS;
            uint32_t const bands = std::max(sms / columns, 1u);
            uint32_t const quad_rows = height / 2;
            uint32_t total = (quad_rows + bands - 1) / bands;
            total += total % 2;
            auto even = [&](uint32_t share)
            {
                return static_cast<int32_t>(std::max(2 * ((total * share + 64) / 128), 2u));
            };
            int32_t const a = even(tiers[0]);
            int32_t const b = even(tiers[1]);
            int32_t const c = std::max(static_cast<int32_t>(total) - a - b, 2);
            return {row_bytes, static_cast<vk::Bool32>(a_red), static_cast<int32_t>(bands), {a, b, c},
                    static_cast<vk::Bool32>(quad_rows % 2), static_cast<vk::Bool32>(mixing), 0, vk::False};
        }

        constexpr auto HOST_ALLOCATION = vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT;
        constexpr auto DMA_BUF = vk::ExternalMemoryHandleTypeFlagBits::eDmaBufEXT;

        // Bytes of an output line, of the Y plane for 4:2:0.
        std::size_t row_bytes(Output output, uint32_t width)
        {
            if (output == Output::ycbcr422)
            {
                return 2 * std::size_t{width};
            }
            if (output == Output::ycbcr420)
            {
                return width;
            }
            return 3 * std::size_t{width};
        }

        // Must match the shader's push constant layout.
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
            std::array<int32_t, 3> black; // red, green, blue
            int32_t white;
            std::array<float, 3> factors;
            std::array<int32_t, 9> matrix;
            uint32_t curve;
            uint32_t flags;
            uint32_t source_layout;
            uint32_t target_layout;
            uint32_t encode;
            uint32_t decode;
            uint32_t target_pitch;
        };
        static_assert(sizeof(Constants) <= 128, "Vulkan guarantees 128 bytes of push constants");
        static_assert(static_cast<int>(Layout::uyvy) == 5 and static_cast<int>(Output::ycbcr420) == 3, "the shader's numbering");

        struct Buffer
        {
            vk::raii::DeviceMemory memory{nullptr};
            vk::raii::Buffer buffer{nullptr};
            vk::DeviceSize size{};
            uint8_t* data{};
            vk::DeviceAddress address{}; // with Context::bayer422
        };

        struct Pinned
        {
            std::span<uint8_t> span; // as the caller gave it
            Buffer buffer;           // over the pages it spans
        };

        struct PinnedDmaBuf
        {
            int fd; // the caller's
            Buffer buffer;
        };

        // Memory that a buffer imports instead of allocating its own.
        struct Import
        {
            void* host{};
            int dma_buf{-1};     // duplicated for the import
            uint32_t types{~0u}; // the memory types that can import it
        };

        struct Unload
        {
            void operator()(void* library) const
            {
                ::dlclose(library);
            }
        };

        std::unexpected<Error> failure(vk::Result result)
        {
            switch (result)
            {
                case vk::Result::eErrorOutOfHostMemory:
                case vk::Result::eErrorOutOfDeviceMemory:
                {
                    return std::unexpected(Error{std::make_error_code(std::errc::not_enough_memory)});
                }
                case vk::Result::eErrorInitializationFailed:
                case vk::Result::eErrorIncompatibleDriver:
                {
                    return make_unexpected(Errc::not_available);
                }
                case vk::Result::eErrorInvalidExternalHandle:
                {
                    return make_unexpected(Errc::not_implemented);
                }
                case vk::Result::eErrorDeviceLost:
                {
                    return make_unexpected(Errc::device_lost);
                }
                default:
                {
                    return make_unexpected(Errc::device_error);
                }
            }
        }

        template<typename T>
        result<void> assign(std::expected<T, vk::Result>&& made, T& into)
        {
            if (not made)
            {
                return failure(made.error());
            }
            into = std::move(*made);
            return {};
        }

        int rank(vk::PhysicalDeviceType type)
        {
            switch (type)
            {
                case vk::PhysicalDeviceType::eDiscreteGpu:   { return 0; }
                case vk::PhysicalDeviceType::eIntegratedGpu: { return 1; }
                case vk::PhysicalDeviceType::eVirtualGpu:    { return 2; }
                case vk::PhysicalDeviceType::eCpu:           { return 4; }
                default:                                     { return 3; }
            }
        }

        nanoseconds since(steady_clock::time_point start)
        {
            return duration_cast<nanoseconds>(steady_clock::now() - start);
        }

        std::unexpected<Error> refuse_422(Errc code, Interpolation interpolation, std::string_view needs)
        {
            std::string_view name = "directional";
            if (interpolation == Interpolation::malvar_quad)
            {
                name = "malvar_quad";
            }
            return make_unexpected(code, std::format("{} needs {}", name, needs));
        }

        // The dispatches of a conversion. bayer422.comp's pipeline is built later, at the frame's stride.
        struct Route
        {
            Scaling scaling;
            Kind kind{Kind::malvar};
            std::size_t filter{};
            bool bayer422{};
            bool half_greens{};
            vk::Pipeline pipeline{};
            vk::Pipeline differences{};
        };
    }

    struct VulkanDemosaic::Context
    {
        ~Context();

        result<void> open_instance();
        result<void> open_device(vk::raii::PhysicalDevice const& physical, uint32_t family, uint32_t timestamp_bits);
        result<void> create_buffer(vk::DeviceSize size, vk::MemoryPropertyFlags required, vk::MemoryPropertyFlags preferred,
                                   Buffer& buffer, Import const& from = {});
        result<void> create_pipeline();
        result<void> create_pipelines(std::span<uint32_t const> code);
        result<vk::Pipeline> bayer422_pipeline(Interpolation interpolation, Bayer422Specialisation const& specialisation);
        // The refusals of submit that the frame's format and size, the settings and the device decide.
        result<Route> route(Admission const& admitted, uint32_t width, uint32_t height, Settings const& settings) const;
        Pinned const* find(uint8_t const* data, std::size_t size) const;

        // The Vulkan library must outlive objects destroyed through it.
        std::unique_ptr<void, Unload> library;
        vk::raii::Instance instance{nullptr};
        vk::PhysicalDeviceMemoryProperties memory{};
        std::string name;
        vk::raii::Device device{nullptr};
        vk::raii::Queue queue{nullptr};
        uint32_t family{};                 // the queue's
        vk::DeviceSize import_alignment{}; // 0 without VK_EXT_external_memory_host
        bool dma_buf_import{};             // VK_EXT_external_memory_dma_buf, enabled
        // Where submit releases dma-bufs: VK_QUEUE_FAMILY_FOREIGN_EXT with VK_EXT_queue_family_foreign, enabled.
        uint32_t foreign{vk::QueueFamilyExternal};
        vk::PhysicalDeviceLimits limits{};
        double tick{};                     // nanoseconds per timestamp tick, 0 without timestamps
        uint64_t tick_mask{};
        bool shader_clock{};               // VK_KHR_shader_clock's subgroup clock, enabled
        bool walker{};                     // fp16 arithmetic, enabled, and relative subgroup shuffles: gbtf runs
        bool shuffles{};                   // every subgroup holds 32 invocations or more: the walker shuffles
        // bayer422.comp's needs: walker's, buffer device addresses, 16 and 64-bit integers, and full subgroups of 32
        // with ballot.
        bool bayer422{};
        bool subgroup_size_control{}; // bayer422.comp requires its subgroup size: VK_EXT_subgroup_size_control, enabled
        // VK_NV_shader_sm_builtins' multiprocessor count, else a guess that only sizes bayer422.comp's bands.
        uint32_t sms{16};
        bool executable_properties{};      // VK_KHR_pipeline_executable_properties, enabled
        std::vector<std::pair<std::string, double>> sm_builtins;
        uint32_t max_width{};
        uint32_t max_height{};

        Buffer source;
        Buffer target;
        Buffer curves;
        Buffer greens;       // from the first mlri frame on, grown to fit larger frames
        Buffer differences;  // from the first mlri frame with a false colour filter on, likewise
        Buffer probes; // once probes are enabled, STAGES per workgroup
        std::size_t probed{}; // values of the conversion in flight or last waited for
        std::vector<Pinned> pinned;
        std::vector<PinnedDmaBuf> dma_bufs;

        vk::raii::DescriptorSetLayout set_layout{nullptr};
        vk::raii::PipelineLayout pipeline_layout{nullptr};
        // The last dispatch of malvar, gbtf and mlri for each false colour filter, at KINDS * filter + kind, the filter
        // pipeline in gbtf's place and none in mlri's past the first; null where the device lacks the shared memory or
        // invocations, or for gbtf the walker's needs.
        std::vector<vk::raii::Pipeline> pipelines;
        vk::raii::Pipeline greens_pipeline{nullptr};
        vk::raii::Pipeline gbtf_differences_pipeline{nullptr};
        vk::raii::Pipeline mlri_differences_pipeline{nullptr};
        vk::raii::Pipeline malvar_differences_pipeline{nullptr}; // with the walker only
        vk::raii::Pipeline copy_pipeline{nullptr};
        vk::raii::ShaderModule directional_module{nullptr};
        vk::raii::ShaderModule malvar_module{nullptr};
        vk::raii::PipelineLayout bayer422_layout{nullptr};
        // The last built of directional, directional with the chroma median, then malvar_quad, each without then with a
        // matrix, each for 12p, 12 and 16-bit samples.
        std::array<Bayer422Pipeline, 18> bayer422_pipelines;
        bool copy_only{};
        vk::raii::DescriptorPool descriptor_pool{nullptr};
        vk::raii::DescriptorSet set{nullptr};
        vk::raii::CommandPool command_pool{nullptr};
        vk::raii::CommandBuffer commands{nullptr};
        vk::raii::QueryPool queries{nullptr};
        vk::raii::Fence fence{nullptr};

        bool busy{};
        bool greens_ran{}; // in the conversion in flight
        bool filter_ran{}; // likewise, after a differences dispatch
        Error failed; // from a fence wait: the fence may never signal
        std::span<uint8_t> out; // where a staged image goes, empty when the target is pinned
        Completion completion{};
    };

    VulkanDemosaic::Context::~Context()
    {
        if (*device)
        {
            std::ignore = device.waitIdle();
        }
    }

    result<void> VulkanDemosaic::Context::open_instance()
    {
        library.reset(::dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL));
        if (not library)
        {
            return make_unexpected(Errc::not_available);
        }
        auto const get_instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(::dlsym(library.get(), "vkGetInstanceProcAddr"));
        if (not get_instance_proc)
        {
            return make_unexpected(Errc::not_available);
        }
        vk::raii::Context const loader{get_instance_proc};
        if (not loader.getDispatcher()->vkCreateInstance)
        {
            return make_unexpected(Errc::not_available);
        }

        vk::ApplicationInfo const application{.pEngineName = "kickcam", .apiVersion = vk::ApiVersion11};
        if (auto created = assign(loader.createInstance({.pApplicationInfo = &application}), instance); not created)
        {
            return created;
        }
        // Dispatchers do not check for missing entry points beyond Vulkan 1.0.
        auto const* const dispatcher = instance.getDispatcher();
        if (not dispatcher->vkGetPhysicalDeviceProperties2 or not dispatcher->vkGetPhysicalDeviceFeatures2)
        {
            return make_unexpected(Errc::not_available);
        }
        return {};
    }

    result<void> VulkanDemosaic::Context::open_device(vk::raii::PhysicalDevice const& physical, uint32_t family,
                                                      uint32_t timestamp_bits)
    {
        vk::PhysicalDeviceProperties const properties = physical.getProperties();
        memory = physical.getMemoryProperties();
        name = properties.deviceName.data();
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

        auto const extensions = physical.enumerateDeviceExtensionProperties(nullptr);
        if (not extensions)
        {
            return failure(extensions.error());
        }
        auto const has = [&](char const* name)
        {
            return std::ranges::any_of(*extensions, [&](vk::ExtensionProperties const& extension)
            {
                return std::strcmp(extension.extensionName, name) == 0;
            });
        };
        bool const host_import = has(vk::EXTExternalMemoryHostExtensionName);
        dma_buf_import = has(vk::KHRExternalMemoryFdExtensionName) and has(vk::EXTExternalMemoryDmaBufExtensionName);
        if (has(vk::KHRPipelineExecutablePropertiesExtensionName))
        {
            auto const chain = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDevicePipelineExecutablePropertiesFeaturesKHR>();
            executable_properties = chain.get<vk::PhysicalDevicePipelineExecutablePropertiesFeaturesKHR>().pipelineExecutableInfo;
        }
        if (has(vk::NVShaderSmBuiltinsExtensionName))
        {
            auto const chain = physical.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceShaderSMBuiltinsPropertiesNV>();
            auto const& builtins = chain.get<vk::PhysicalDeviceShaderSMBuiltinsPropertiesNV>();
            sm_builtins = {{"SMs", builtins.shaderSMCount}, {"warps per SM", builtins.shaderWarpsPerSM}};
            sms = builtins.shaderSMCount;
        }
        if (has(vk::KHRShaderClockExtensionName))
        {
            auto const chain = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceShaderClockFeaturesKHR>();
            shader_clock = chain.get<vk::PhysicalDeviceShaderClockFeaturesKHR>().shaderSubgroupClock;
        }
        bool float16 = false;
        if (has(vk::KHRShaderFloat16Int8ExtensionName))
        {
            auto const chain = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceShaderFloat16Int8FeaturesKHR>();
            float16 = chain.get<vk::PhysicalDeviceShaderFloat16Int8FeaturesKHR>().shaderFloat16;
        }
        auto const subgroup_chain = physical.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceSubgroupProperties>();
        auto const& subgroups = subgroup_chain.get<vk::PhysicalDeviceSubgroupProperties>();
        vk::SubgroupFeatureFlags const relative = vk::SubgroupFeatureFlagBits::eBasic | vk::SubgroupFeatureFlagBits::eShuffleRelative;
        walker = float16 and (subgroups.supportedStages & vk::ShaderStageFlagBits::eCompute)
                 and (subgroups.supportedOperations & relative) == relative;
        // Devices that vary the subgroup size report its largest.
        uint32_t least_subgroup = subgroups.subgroupSize;
        bool sized = false;
        if (has(vk::EXTSubgroupSizeControlExtensionName))
        {
            auto const chain = physical.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceSubgroupSizeControlPropertiesEXT>();
            auto const& control = chain.get<vk::PhysicalDeviceSubgroupSizeControlPropertiesEXT>();
            least_subgroup = control.minSubgroupSize;
            auto const features = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceSubgroupSizeControlFeaturesEXT>();
            auto const& enabled = features.get<vk::PhysicalDeviceSubgroupSizeControlFeaturesEXT>();
            sized = enabled.subgroupSizeControl and enabled.computeFullSubgroups and control.minSubgroupSize <= BAYER422_LANES
                    and control.maxSubgroupSize >= BAYER422_LANES
                    and (control.requiredSubgroupSizeStages & vk::ShaderStageFlagBits::eCompute)
                    and control.maxComputeWorkgroupSubgroups >= BAYER422_INVOCATIONS / BAYER422_LANES;
        }
        shuffles = least_subgroup >= WALKER_LANES;
        bool const lanes = sized or (least_subgroup == BAYER422_LANES and subgroups.subgroupSize == BAYER422_LANES);
        if (walker and has(vk::KHRBufferDeviceAddressExtensionName) and lanes
            and (subgroups.supportedOperations & vk::SubgroupFeatureFlagBits::eBallot)
            and limits.maxComputeWorkGroupInvocations >= BAYER422_INVOCATIONS)
        {
            auto const chain = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceBufferDeviceAddressFeatures>();
            vk::PhysicalDeviceFeatures const& core = chain.get<vk::PhysicalDeviceFeatures2>().features;
            bayer422 = chain.get<vk::PhysicalDeviceBufferDeviceAddressFeatures>().bufferDeviceAddress and core.shaderInt16
                       and core.shaderInt64;
            subgroup_size_control = bayer422 and sized;
        }
        if (host_import)
        {
            auto const chain = physical.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceExternalMemoryHostPropertiesEXT>();
            import_alignment = chain.get<vk::PhysicalDeviceExternalMemoryHostPropertiesEXT>().minImportedHostPointerAlignment;
        }

        float const priority = 1.0f;
        vk::DeviceQueueCreateInfo const queue_info{.queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
        std::array<char const*, 9> enabled{};
        uint32_t count = 0;
        if (host_import)
        {
            enabled[count++] = vk::EXTExternalMemoryHostExtensionName;
        }
        if (dma_buf_import)
        {
            enabled[count++] = vk::KHRExternalMemoryFdExtensionName;
            enabled[count++] = vk::EXTExternalMemoryDmaBufExtensionName;
            if (has(vk::EXTQueueFamilyForeignExtensionName))
            {
                enabled[count++] = vk::EXTQueueFamilyForeignExtensionName;
                foreign = vk::QueueFamilyForeignEXT;
            }
        }
        vk::PhysicalDevicePipelineExecutablePropertiesFeaturesKHR executables{.pipelineExecutableInfo = vk::True};
        vk::PhysicalDeviceShaderClockFeaturesKHR clock{.shaderSubgroupClock = vk::True};
        vk::PhysicalDeviceShaderFloat16Int8FeaturesKHR arithmetic{.shaderFloat16 = vk::True};
        vk::PhysicalDeviceBufferDeviceAddressFeatures addresses{.bufferDeviceAddress = vk::True};
        vk::PhysicalDeviceSubgroupSizeControlFeaturesEXT size_control{.subgroupSizeControl = vk::True,
                                                                      .computeFullSubgroups = vk::True};
        vk::PhysicalDeviceFeatures core{};
        vk::PhysicalDevice16BitStorageFeatures storage{.storageBuffer16BitAccess = vk::True};
        if (executable_properties)
        {
            enabled[count++] = vk::KHRPipelineExecutablePropertiesExtensionName;
            executables.pNext = storage.pNext;
            storage.pNext = &executables;
        }
        if (shader_clock)
        {
            enabled[count++] = vk::KHRShaderClockExtensionName;
            clock.pNext = storage.pNext;
            storage.pNext = &clock;
        }
        if (walker)
        {
            enabled[count++] = vk::KHRShaderFloat16Int8ExtensionName;
            arithmetic.pNext = storage.pNext;
            storage.pNext = &arithmetic;
        }
        if (bayer422)
        {
            enabled[count++] = vk::KHRBufferDeviceAddressExtensionName;
            addresses.pNext = storage.pNext;
            storage.pNext = &addresses;
            core.shaderInt16 = vk::True;
            core.shaderInt64 = vk::True;
        }
        if (subgroup_size_control)
        {
            enabled[count++] = vk::EXTSubgroupSizeControlExtensionName;
            size_control.pNext = storage.pNext;
            storage.pNext = &size_control;
        }
        vk::DeviceCreateInfo const info{.pNext = &storage, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
                                        .enabledExtensionCount = count, .ppEnabledExtensionNames = enabled.data(),
                                        .pEnabledFeatures = &core};
        if (auto created = assign(physical.createDevice(info), device); not created)
        {
            return created;
        }
        // An advertised extension can lack the entry point pin() needs.
        if (host_import and device.getDispatcher()->vkGetMemoryHostPointerPropertiesEXT == nullptr)
        {
            import_alignment = 0;
        }
        if (device.getDispatcher()->vkGetMemoryFdPropertiesKHR == nullptr)
        {
            dma_buf_import = false;
        }
        if (device.getDispatcher()->vkGetBufferDeviceAddressKHR == nullptr)
        {
            bayer422 = false;
        }
        queue = device.getQueue(family, 0);
        this->family = family;
        return {};
    }

    result<void> VulkanDemosaic::Context::create_buffer(vk::DeviceSize size, vk::MemoryPropertyFlags required,
                                                        vk::MemoryPropertyFlags preferred, Buffer& buffer, Import const& from)
    {
        if (size > limits.maxStorageBufferRange)
        {
            return make_unexpected(Errc::out_of_range);
        }
        bool const imported = from.host or from.dma_buf >= 0;
        vk::ExternalMemoryBufferCreateInfo external{.handleTypes = HOST_ALLOCATION};
        if (from.dma_buf >= 0)
        {
            external.handleTypes = DMA_BUF;
        }
        vk::BufferCreateInfo info{.size = size, .usage = vk::BufferUsageFlagBits::eStorageBuffer};
        if (bayer422)
        {
            info.usage |= vk::BufferUsageFlagBits::eShaderDeviceAddress;
        }
        if (imported)
        {
            info.pNext = &external;
        }
        if (auto created = assign(device.createBuffer(info), buffer.buffer); not created)
        {
            return created;
        }
        buffer.size = size;
        vk::MemoryRequirements const requirements = buffer.buffer.getMemoryRequirements();
        if (imported and requirements.size > size)
        {
            return make_unexpected(Errc::not_implemented);
        }

        uint32_t type = memory.memoryTypeCount;
        for (vk::MemoryPropertyFlags const wanted : {required | preferred, required})
        {
            for (uint32_t i = 0; i < memory.memoryTypeCount and type == memory.memoryTypeCount; ++i)
            {
                bool const allowed = (requirements.memoryTypeBits & from.types & (1u << i)) != 0;
                if (allowed and (memory.memoryTypes[i].propertyFlags & wanted) == wanted)
                {
                    type = i;
                }
            }
        }
        if (type == memory.memoryTypeCount)
        {
            return make_unexpected(Errc::not_implemented);
        }

        vk::ImportMemoryHostPointerInfoEXT const host_import{.handleType = HOST_ALLOCATION, .pHostPointer = from.host};
        vk::MemoryDedicatedAllocateInfo const dedicated{.buffer = *buffer.buffer};
        vk::ImportMemoryFdInfoKHR fd_import{.pNext = &dedicated, .handleType = DMA_BUF, .fd = -1};
        vk::MemoryAllocateInfo allocation{.allocationSize = std::max(requirements.size, size), .memoryTypeIndex = type};
        if (from.host)
        {
            allocation.pNext = &host_import;
        }
        if (from.dma_buf >= 0)
        {
            // A successful import owns the descriptor.
            fd_import.fd = ::dup(from.dma_buf);
            if (fd_import.fd < 0)
            {
                return std::unexpected(Error{std::error_code{errno, std::system_category()}});
            }
            allocation.pNext = &fd_import;
        }
        vk::MemoryAllocateFlagsInfo const flags{.pNext = allocation.pNext, .flags = vk::MemoryAllocateFlagBits::eDeviceAddress};
        if (bayer422)
        {
            allocation.pNext = &flags;
        }
        if (auto allocated = assign(device.allocateMemory(allocation), buffer.memory); not allocated)
        {
            if (fd_import.fd >= 0)
            {
                ::close(fd_import.fd);
            }
            return allocated;
        }
        if (auto bound = buffer.buffer.bindMemory(*buffer.memory, 0); not bound)
        {
            return failure(bound.error());
        }
        if (bayer422)
        {
            buffer.address = device.getBufferAddressKHR({.buffer = *buffer.buffer});
        }
        buffer.data = static_cast<uint8_t*>(from.host);
        if (not imported and (memory.memoryTypes[type].propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible))
        {
            auto mapped = buffer.memory.mapMemory(0, vk::WholeSize, {});
            if (not mapped)
            {
                return failure(mapped.error());
            }
            buffer.data = static_cast<uint8_t*>(*mapped);
        }
        return {};
    }

    result<void> VulkanDemosaic::Context::create_pipeline()
    {
        std::array<vk::DescriptorSetLayoutBinding, 6> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
        {
            bindings[i] = {.binding = i, .descriptorType = vk::DescriptorType::eStorageBuffer, .descriptorCount = 1,
                           .stageFlags = vk::ShaderStageFlagBits::eCompute};
        }
        vk::DescriptorSetLayoutCreateInfo const set_info{.bindingCount = bindings.size(), .pBindings = bindings.data()};
        if (auto created = assign(device.createDescriptorSetLayout(set_info), set_layout); not created)
        {
            return created;
        }

        vk::PushConstantRange const constants{.stageFlags = vk::ShaderStageFlagBits::eCompute, .size = sizeof(Constants)};
        vk::PipelineLayoutCreateInfo const layout_info{.setLayoutCount = 1, .pSetLayouts = &*set_layout,
                                                       .pushConstantRangeCount = 1, .pPushConstantRanges = &constants};
        if (auto created = assign(device.createPipelineLayout(layout_info), pipeline_layout); not created)
        {
            return created;
        }

        if (bayer422)
        {
            if (auto created = assign(device.createShaderModule({.codeSize = sizeof(BAYER422_SPIRV), .pCode = BAYER422_SPIRV}),
                                      directional_module);
                not created)
            {
                return created;
            }
            if (auto created = assign(device.createShaderModule({.codeSize = sizeof(BAYER422_MALVAR_SPIRV), .pCode = BAYER422_MALVAR_SPIRV}),
                                      malvar_module);
                not created)
            {
                return created;
            }
            vk::PushConstantRange const bayer422_constants{.stageFlags = vk::ShaderStageFlagBits::eCompute,
                                                           .size = sizeof(Bayer422Constants)};
            if (auto created = assign(device.createPipelineLayout({.pushConstantRangeCount = 1, .pPushConstantRanges = &bayer422_constants}),
                                      bayer422_layout);
                not created)
            {
                return created;
            }
        }
        return create_pipelines(DEMOSAIC_SPIRV);
    }

    result<vk::Pipeline> VulkanDemosaic::Context::bayer422_pipeline(Interpolation interpolation,
                                                                    Bayer422Specialisation const& specialisation)
    {
        std::size_t depth = 0;
        if (specialisation.word_depth == 12)
        {
            depth = 1;
        }
        else if (specialisation.word_depth == 16)
        {
            depth = 2;
        }
        std::size_t kind = 2 * specialisation.chroma_median + specialisation.mixing;
        if (interpolation == Interpolation::malvar_quad)
        {
            kind = 4 + specialisation.mixing;
        }
        Bayer422Pipeline& last = bayer422_pipelines[3 * kind + depth];
        if (*last.pipeline and last.specialisation == specialisation)
        {
            return *last.pipeline;
        }
        vk::ShaderModule module = *directional_module;
        if (interpolation == Interpolation::malvar_quad)
        {
            module = *malvar_module;
        }
        std::array<vk::SpecializationMapEntry, 10> const entries{{
            {.constantID = 0, .offset = offsetof(Bayer422Specialisation, row_bytes), .size = sizeof(uint32_t)},
            {.constantID = 1, .offset = offsetof(Bayer422Specialisation, a_red), .size = sizeof(vk::Bool32)},
            {.constantID = 2, .offset = offsetof(Bayer422Specialisation, bands), .size = sizeof(int32_t)},
            {.constantID = 3, .offset = offsetof(Bayer422Specialisation, segments), .size = sizeof(int32_t)},
            {.constantID = 4, .offset = offsetof(Bayer422Specialisation, segments) + sizeof(int32_t), .size = sizeof(int32_t)},
            {.constantID = 5, .offset = offsetof(Bayer422Specialisation, segments) + 2 * sizeof(int32_t), .size = sizeof(int32_t)},
            {.constantID = 6, .offset = offsetof(Bayer422Specialisation, odd), .size = sizeof(vk::Bool32)},
            {.constantID = 7, .offset = offsetof(Bayer422Specialisation, mixing), .size = sizeof(vk::Bool32)},
            {.constantID = 8, .offset = offsetof(Bayer422Specialisation, word_depth), .size = sizeof(uint32_t)},
            {.constantID = 9, .offset = offsetof(Bayer422Specialisation, chroma_median), .size = sizeof(vk::Bool32)},
        }};
        vk::SpecializationInfo const info{.mapEntryCount = entries.size(), .pMapEntries = entries.data(),
                                          .dataSize = sizeof(specialisation), .pData = &specialisation};
        vk::PipelineCreateFlags flags{};
        if (executable_properties)
        {
            flags = vk::PipelineCreateFlagBits::eCaptureStatisticsKHR;
        }
        vk::PipelineShaderStageRequiredSubgroupSizeCreateInfoEXT const lanes{.requiredSubgroupSize = BAYER422_LANES};
        vk::PipelineShaderStageCreateInfo stage{.stage = vk::ShaderStageFlagBits::eCompute, .module = module, .pName = "main",
                                                .pSpecializationInfo = &info};
        if (subgroup_size_control)
        {
            stage.pNext = &lanes;
            stage.flags = vk::PipelineShaderStageCreateFlagBits::eRequireFullSubgroupsEXT;
        }
        vk::ComputePipelineCreateInfo const pipeline_info{.flags = flags, .stage = stage, .layout = *bayer422_layout};
        vk::raii::Pipeline pipeline{nullptr};
        if (auto created = assign(device.createComputePipeline(nullptr, pipeline_info), pipeline); not created)
        {
            return std::unexpected(created.error());
        }
        last = {specialisation, std::move(pipeline)};
        return *last.pipeline;
    }

    result<void> VulkanDemosaic::Context::create_pipelines(std::span<uint32_t const> code)
    {
        vk::raii::ShaderModule module{nullptr};
        if (auto created = assign(device.createShaderModule({.codeSize = code.size_bytes(), .pCode = code.data()}), module);
            not created)
        {
            return created;
        }
        // The walker's module declares fp16 arithmetic and subgroup shuffles, which a device without them rejects.
        vk::raii::ShaderModule walker_module{nullptr};
        if (walker)
        {
            vk::ShaderModuleCreateInfo const info{.codeSize = sizeof(DEMOSAIC_WALKER_SPIRV), .pCode = DEMOSAIC_WALKER_SPIRV};
            if (auto created = assign(device.createShaderModule(info), walker_module); not created)
            {
                return created;
            }
        }
        std::array<vk::SpecializationMapEntry, 13> const entries{{
            {.constantID = 0, .offset = offsetof(Specialisation, rows), .size = sizeof(uint32_t)},
            {.constantID = 1, .offset = offsetof(Specialisation, gbtf), .size = sizeof(vk::Bool32)},
            {.constantID = 2, .offset = offsetof(Specialisation, shared), .size = sizeof(int32_t)},
            {.constantID = 3, .offset = offsetof(Specialisation, median), .size = sizeof(vk::Bool32)},
            {.constantID = 4, .offset = offsetof(Specialisation, mlri), .size = sizeof(vk::Bool32)},
            {.constantID = 5, .offset = offsetof(Specialisation, greens), .size = sizeof(vk::Bool32)},
            {.constantID = 6, .offset = offsetof(Specialisation, filter), .size = sizeof(vk::Bool32)},
            {.constantID = 7, .offset = offsetof(Specialisation, guided), .size = sizeof(vk::Bool32)},
            {.constantID = 8, .offset = offsetof(Specialisation, differences), .size = sizeof(vk::Bool32)},
            {.constantID = 9, .offset = offsetof(Specialisation, copy), .size = sizeof(vk::Bool32)},
            {.constantID = 10, .offset = offsetof(Specialisation, radius), .size = sizeof(int32_t)},
            {.constantID = 11, .offset = offsetof(Specialisation, shuffles), .size = sizeof(vk::Bool32)},
            {.constantID = 12, .offset = offsetof(Specialisation, linear), .size = sizeof(vk::Bool32)},
        }};
        vk::PipelineCreateFlags flags{};
        if (executable_properties)
        {
            flags = vk::PipelineCreateFlagBits::eCaptureStatisticsKHR;
        }
        auto create = [&](vk::raii::ShaderModule const& from, Specialisation const& values, vk::raii::Pipeline& into)
        {
            vk::SpecializationInfo const specialisation{.mapEntryCount = entries.size(), .pMapEntries = entries.data(),
                                                        .dataSize = sizeof(values), .pData = &values};
            vk::ComputePipelineCreateInfo const pipeline_info{
                .flags = flags,
                .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *from, .pName = "main",
                          .pSpecializationInfo = &specialisation},
                .layout = *pipeline_layout};
            return assign(device.createComputePipeline(nullptr, pipeline_info), into);
        };
        auto specialise = [&](Kind kind, std::size_t filter, vk::raii::Pipeline& into, bool copy = false) -> result<void>
        {
            bool const gbtf = kind != Kind::malvar and kind != Kind::filter and kind != Kind::malvar_differences;
            bool const mlri = kind == Kind::mlri or kind == Kind::mlri_differences;
            uint32_t const tile_height = tile_height_of(kind, filter);
            uint32_t const rows = tile_height / 2;
            int32_t const shared = shared_size(kind, filter, tile_height);
            if (limits.maxComputeSharedMemorySize < static_cast<uint32_t>(shared) * sizeof(int32_t)
                or limits.maxComputeWorkGroupInvocations < 16 * rows)
            {
                return {};
            }
            Specialisation const values{rows, static_cast<vk::Bool32>(gbtf), shared, static_cast<vk::Bool32>(filter == MEDIAN),
                                        static_cast<vk::Bool32>(mlri), static_cast<vk::Bool32>(kind == Kind::greens),
                                        static_cast<vk::Bool32>(kind == Kind::filter), static_cast<vk::Bool32>(guided(filter)),
                                        static_cast<vk::Bool32>(kind == Kind::gbtf_differences or kind == Kind::mlri_differences
                                                                or kind == Kind::malvar_differences),
                                        static_cast<vk::Bool32>(copy), radius_of(filter), vk::False, vk::False};
            return create(module, values, into);
        };
        // gbtf's walker, writing the output or, before a false colour filter, Greens and Differences.
        auto walk = [&](bool differences, vk::raii::Pipeline& into) -> result<void>
        {
            if (not walker)
            {
                return {};
            }
            uint32_t slots = WALKER_SLOTS;
            if (not shuffles)
            {
                slots += 1;
            }
            Specialisation values{};
            values.rows = WALKER_ROWS;
            values.shared = static_cast<int32_t>(slots * WALKER_LANES * WALKER_ROWS);
            values.differences = static_cast<vk::Bool32>(differences);
            values.shuffles = static_cast<vk::Bool32>(shuffles);
            return create(walker_module, values, into);
        };
        // The guided filter's walker; without shuffles, it exchanges words past the gbtf walker's rings.
        auto guide = [&](std::size_t filter, bool linear, vk::raii::Pipeline& into) -> result<void>
        {
            Specialisation values{};
            values.rows = GUIDED_ROWS;
            values.shared = 1;
            if (not shuffles)
            {
                values.shared = static_cast<int32_t>((WALKER_SLOTS + 1) * WALKER_LANES * GUIDED_ROWS);
            }
            values.filter = vk::True;
            values.guided = vk::True;
            values.radius = radius_of(filter);
            values.shuffles = static_cast<vk::Bool32>(shuffles);
            values.linear = static_cast<vk::Bool32>(linear);
            return create(walker_module, values, into);
        };
        // Built aside: a failure keeps the set in use whole.
        vk::raii::Pipeline greens{nullptr};
        vk::raii::Pipeline gbtf_differences{nullptr};
        vk::raii::Pipeline mlri_differences{nullptr};
        vk::raii::Pipeline malvar_differences{nullptr};
        vk::raii::Pipeline copy{nullptr};
        std::vector<vk::raii::Pipeline> built;
        if (auto created = specialise(Kind::greens, 0, greens); not created)
        {
            return created;
        }
        if (auto created = walk(true, gbtf_differences); not created)
        {
            return created;
        }
        if (auto created = specialise(Kind::mlri_differences, 0, mlri_differences); not created)
        {
            return created;
        }
        if (walker)
        {
            if (auto created = specialise(Kind::malvar_differences, 0, malvar_differences); not created)
            {
                return created;
            }
        }
        if (auto created = specialise(Kind::malvar, 0, copy, true); not created)
        {
            return created;
        }
        for (std::size_t filter = 0; filter < FILTERS; ++filter)
        {
            for (Kind kind : {Kind::malvar, Kind::gbtf, Kind::mlri})
            {
                built.emplace_back(nullptr);
                if (filter > 0 and kind == Kind::gbtf)
                {
                    kind = Kind::filter;
                }
                if ((kind == Kind::mlri and filter > 0) or (kind == Kind::mlri and not *greens))
                {
                    continue;
                }
                // The guided filter's walker follows malvar's differences instead, without the sRGB decode.
                if (kind == Kind::malvar and guided(filter) and *malvar_differences)
                {
                    if (auto created = guide(filter, true, built.back()); not created)
                    {
                        return created;
                    }
                    continue;
                }
                if (kind == Kind::gbtf)
                {
                    if (auto created = walk(false, built.back()); not created)
                    {
                        return created;
                    }
                    continue;
                }
                if (kind == Kind::filter and guided(filter) and walker)
                {
                    if (auto created = guide(filter, false, built.back()); not created)
                    {
                        return created;
                    }
                    continue;
                }
                if (auto created = specialise(kind, filter, built.back()); not created)
                {
                    return created;
                }
            }
        }
        pipelines = std::move(built);
        greens_pipeline = std::move(greens);
        gbtf_differences_pipeline = std::move(gbtf_differences);
        mlri_differences_pipeline = std::move(mlri_differences);
        malvar_differences_pipeline = std::move(malvar_differences);
        copy_pipeline = std::move(copy);
        return {};
    }

    result<Route> VulkanDemosaic::Context::route(Admission const& admitted, uint32_t width, uint32_t height,
                                                 Settings const& settings) const
    {
        Format const& format = admitted.format;
        Layout const layout = format.layout;
        if (layout != Layout::bayer and layout != Layout::rgb and layout != Layout::bgr and layout != Layout::yuyv
            and layout != Layout::uyvy)
        {
            return make_unexpected(Errc::not_implemented);
        }
        if (width % 2 != 0 or width > max_width or height > max_height or (layout == Layout::bayer and (width < 4 or height < 3)))
        {
            return make_unexpected(Errc::out_of_range);
        }
        Route route{.scaling = scaling_of(settings, format.depth)};
        Detail const& detail = settings.detail;
        Interpolation const interpolation = detail.interpolation;
        route.bayer422 = layout == Layout::bayer and not copy_only
                         and (interpolation == Interpolation::directional or interpolation == Interpolation::malvar_quad);
        if (route.bayer422)
        {
            if (not bayer422)
            {
                return make_unexpected(Errc::not_implemented, "not on this device");
            }
            if ((format.depth != Depth::packed12p and format.depth != Depth::bits12 and format.depth != Depth::bits16)
                or format.red_x != format.red_y)
            {
                return refuse_422(Errc::not_implemented, interpolation, "BayerRG or BayerBG input, 12p, 12 or 16 bits");
            }
            if (settings.pixel_format != pfnc::YCbCr601_422_8)
            {
                return refuse_422(Errc::not_implemented, interpolation, "YCbCr601_422_8 output");
            }
            if (settings.curve != Curve::srgb or gamma_index(settings.gamma) != gamma_index(1.0f))
            {
                return refuse_422(Errc::not_implemented, interpolation, "the sRGB curve with gamma 1");
            }
            if (settings.reverse_x or settings.reverse_y)
            {
                return refuse_422(Errc::not_implemented, interpolation, "no reverse_x or reverse_y");
            }
            if (interpolation == Interpolation::malvar_quad and detail.false_colour != FalseColour::none)
            {
                return refuse_422(Errc::not_implemented, interpolation, "no false colour filter");
            }
            if (detail.false_colour == FalseColour::guided)
            {
                return refuse_422(Errc::not_implemented, interpolation, "no false colour filter or the median");
            }
            if (width % 8 != 0)
            {
                return refuse_422(Errc::not_implemented, interpolation, "a width multiple of 8");
            }
            if (height % 2 != 0)
            {
                return refuse_422(Errc::not_implemented, interpolation, "an even height");
            }
            // bayer422.comp scales samples by 2^18 x factor in fp16, 2^22 x factor for 16-bit samples, and malvar_quad
            // divides by that scale: it must be finite, and a normal fp16 for malvar_quad.
            float units = 262144.0f;
            if (format.depth == Depth::bits16)
            {
                units = 4194304.0f;
            }
            for (float factor : route.scaling.factors)
            {
                float const scale = units * (factor / ONE);
                if (scale > 65504.0f)
                {
                    return refuse_422(Errc::out_of_range, interpolation, "gains at most 1023 x (white - black)");
                }
                if (interpolation == Interpolation::malvar_quad and scale < 0x1p-14f)
                {
                    return refuse_422(Errc::out_of_range, interpolation, "gains at least 2^-20 x (white - black)");
                }
            }
            return route;
        }
        if (layout == Layout::bayer and not copy_only)
        {
            if (detail.false_colour == FalseColour::median)
            {
                route.filter = MEDIAN;
            }
            if (detail.false_colour == FalseColour::guided)
            {
                route.filter = GUIDED;
                if (detail.guided_window == GuidedWindow::three)
                {
                    route.filter = GUIDED_THREE;
                }
            }
            if (interpolation == Interpolation::gbtf)
            {
                route.kind = Kind::gbtf;
            }
            if (interpolation == Interpolation::mlri)
            {
                route.kind = Kind::mlri;
            }
        }
        std::size_t const filter = route.filter;
        Kind const kind = route.kind;
        route.pipeline = *pipelines[KINDS * filter + static_cast<std::size_t>(kind)];
        if (layout == Layout::bayer and copy_only)
        {
            route.pipeline = *copy_pipeline;
        }
        bool const apart = filter > 0 and (kind != Kind::malvar or (guided(filter) and *malvar_differences_pipeline));
        if (apart)
        {
            route.pipeline = *pipelines[KINDS * filter + static_cast<std::size_t>(Kind::gbtf)];
            route.differences = *gbtf_differences_pipeline;
            route.half_greens = kind != Kind::mlri;
            if (kind == Kind::mlri)
            {
                route.differences = *mlri_differences_pipeline;
            }
            if (kind == Kind::malvar)
            {
                route.pipeline = *pipelines[KINDS * filter + static_cast<std::size_t>(Kind::malvar)];
                route.differences = *malvar_differences_pipeline;
            }
        }
        if (not route.pipeline or (apart and not route.differences) or (kind == Kind::mlri and not *greens_pipeline))
        {
            return make_unexpected(Errc::not_implemented, "not on this device");
        }
        return route;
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
        auto context = std::make_unique<Context>();
        if (auto opened = context->open_instance(); not opened)
        {
            return std::unexpected(opened.error());
        }
        auto devices = context->instance.enumeratePhysicalDevices();
        if (not devices)
        {
            return failure(devices.error());
        }
        std::vector<std::string> names;
        for (vk::raii::PhysicalDevice const& device : *devices)
        {
            names.emplace_back(device.getProperties().deviceName.data());
        }
        return names;
    }

    result<VulkanDemosaic> VulkanDemosaic::create(uint32_t max_width, uint32_t max_height, std::optional<std::size_t> device,
                                                  Devices kind)
    {
        assert(max_width > 0 and max_height > 0);
        auto context = std::make_unique<Context>();
        Context& c = *context;
        if (auto opened = c.open_instance(); not opened)
        {
            return std::unexpected(opened.error());
        }
        auto devices = c.instance.enumeratePhysicalDevices();
        if (not devices)
        {
            return failure(devices.error());
        }
        if (device and *device >= devices->size())
        {
            return make_unexpected(Errc::out_of_range);
        }

        vk::raii::PhysicalDevice const* chosen = nullptr;
        uint32_t chosen_family = 0;
        uint32_t timestamp_bits = 0;
        int best = 0;
        for (std::size_t i = 0; i < devices->size(); ++i)
        {
            if (device and *device != i)
            {
                continue;
            }
            vk::raii::PhysicalDevice const& physical = (*devices)[i];
            vk::PhysicalDeviceProperties const properties = physical.getProperties();
            if (properties.apiVersion < vk::ApiVersion11
                or (kind == Devices::gpu and properties.deviceType == vk::PhysicalDeviceType::eCpu))
            {
                continue;
            }
            auto const features = physical.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDevice16BitStorageFeatures>();
            if (not features.get<vk::PhysicalDevice16BitStorageFeatures>().storageBuffer16BitAccess)
            {
                continue;
            }
            std::vector<vk::QueueFamilyProperties> const families = physical.getQueueFamilyProperties();
            auto const compute = std::ranges::find_if(families, [](vk::QueueFamilyProperties const& family)
            {
                return static_cast<bool>(family.queueFlags & vk::QueueFlagBits::eCompute);
            });
            if (compute == families.end())
            {
                continue;
            }
            int const preference = rank(properties.deviceType);
            if (chosen == nullptr or preference < best)
            {
                chosen = &physical;
                chosen_family = static_cast<uint32_t>(compute - families.begin());
                timestamp_bits = compute->timestampValidBits;
                best = preference;
            }
        }
        if (chosen == nullptr)
        {
            return make_unexpected(Errc::not_available);
        }
        if (auto opened = c.open_device(*chosen, chosen_family, timestamp_bits); not opened)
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
        vk::DeviceSize const pixels = vk::DeviceSize{max_width} * max_height;
        vk::MemoryPropertyFlags const visible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
        if (auto created = c.create_buffer((3 * pixels + 3) / 4 * 4, visible, vk::MemoryPropertyFlagBits::eDeviceLocal, c.source);
            not created)
        {
            return std::unexpected(created.error());
        }
        if (auto created = c.create_buffer((3 * pixels + 3) / 4 * 4, visible, vk::MemoryPropertyFlagBits::eHostCached, c.target);
            not created)
        {
            return std::unexpected(created.error());
        }
        vk::DeviceSize const transforms = 2 * ENCODINGS.size() * TRANSFORM_SIZE;
        if (auto created = c.create_buffer((TRANSFORMS + transforms) * sizeof(uint32_t), visible,
                                           vk::MemoryPropertyFlagBits::eDeviceLocal, c.curves);
            not created)
        {
            return std::unexpected(created.error());
        }
        uint16_t* const tables = reinterpret_cast<uint16_t*>(c.curves.data);
        std::ranges::copy(srgb_tables().encode, tables);
        std::ranges::copy(srgb_tables().decode, tables + ONE + 1);
        uint32_t* const codes = reinterpret_cast<uint32_t*>(c.curves.data);
        for (Curve curve : {Curve::linear, Curve::srgb})
        {
            for (std::size_t gamma = 0; gamma < GAMMAS; ++gamma)
            {
                std::ranges::copy(tabulate(curve, gamma), codes + curve_index(curve, gamma));
            }
        }
        for (Encoding encoding : ENCODINGS)
        {
            for (bool to_rgb : {false, true})
            {
                Transform t = transform(Encoding::rgb, encoding);
                if (to_rgb)
                {
                    t = transform(encoding, Encoding::rgb);
                }
                int32_t* const at = reinterpret_cast<int32_t*>(codes + transform_index(encoding, to_rgb));
                std::ranges::copy(t.matrix, at);
                std::ranges::copy(t.offset, at + t.matrix.size());
            }
        }

        if (auto created = c.create_pipeline(); not created)
        {
            return std::unexpected(created.error());
        }

        vk::DescriptorPoolSize const pool_size{.type = vk::DescriptorType::eStorageBuffer, .descriptorCount = 6};
        // vk::raii::DescriptorSet frees itself, which the pool must allow.
        vk::DescriptorPoolCreateInfo const pool_info{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, .maxSets = 1,
                                                     .poolSizeCount = 1, .pPoolSizes = &pool_size};
        if (auto created = assign(c.device.createDescriptorPool(pool_info), c.descriptor_pool); not created)
        {
            return std::unexpected(created.error());
        }
        auto sets = c.device.allocateDescriptorSets({.descriptorPool = *c.descriptor_pool, .descriptorSetCount = 1,
                                                     .pSetLayouts = &*c.set_layout});
        if (not sets)
        {
            return failure(sets.error());
        }
        c.set = std::move(sets->front());

        vk::CommandPoolCreateInfo const command_pool_info{.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                                                          .queueFamilyIndex = chosen_family};
        if (auto created = assign(c.device.createCommandPool(command_pool_info), c.command_pool); not created)
        {
            return std::unexpected(created.error());
        }
        auto commands = c.device.allocateCommandBuffers({.commandPool = *c.command_pool, .level = vk::CommandBufferLevel::ePrimary,
                                                         .commandBufferCount = 1});
        if (not commands)
        {
            return failure(commands.error());
        }
        c.commands = std::move(commands->front());

        if (c.tick > 0.0)
        {
            vk::QueryPoolCreateInfo const query_info{.queryType = vk::QueryType::eTimestamp, .queryCount = QUERIES};
            if (auto created = assign(c.device.createQueryPool(query_info), c.queries); not created)
            {
                return std::unexpected(created.error());
            }
        }

        if (auto created = assign(c.device.createFence({}), c.fence); not created)
        {
            return std::unexpected(created.error());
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
        // Importing maps whole pages, including bytes outside the buffer. An alignment above the page size could also
        // cover pages the process never mapped.
        uintptr_t const start = reinterpret_cast<uintptr_t>(buffer.data());
        if (c.import_alignment > static_cast<vk::DeviceSize>(::sysconf(_SC_PAGESIZE))
            and (start % c.import_alignment != 0 or (start + buffer.size()) % c.import_alignment != 0))
        {
            return make_unexpected(Errc::not_implemented);
        }
        uintptr_t const base = start / c.import_alignment * c.import_alignment;
        uintptr_t const end = (start + buffer.size() + c.import_alignment - 1) / c.import_alignment * c.import_alignment;
        void* const pages = reinterpret_cast<void*>(base);
        auto const host = c.device.getMemoryHostPointerPropertiesEXT(HOST_ALLOCATION, pages);
        if (not host)
        {
            return failure(host.error());
        }

        // Coherent memory makes host writes visible at submit without a flush.
        Pinned entry{buffer, {}};
        if (auto created = c.create_buffer(end - base, vk::MemoryPropertyFlagBits::eHostCoherent, {}, entry.buffer,
                                           {.host = pages, .types = host->memoryTypeBits});
            not created)
        {
            return created;
        }
        c.pinned.push_back(std::move(entry));
        return {};
    }

    result<void> VulkanDemosaic::pin(int dma_buf)
    {
        Context& c = *context_;
        assert(std::ranges::find(c.dma_bufs, dma_buf, &PinnedDmaBuf::fd) == c.dma_bufs.end());
        if (not c.dma_buf_import)
        {
            return make_unexpected(Errc::not_implemented);
        }
        auto const properties = c.device.getMemoryFdPropertiesKHR(DMA_BUF, dma_buf);
        if (not properties)
        {
            return failure(properties.error());
        }
        off_t const size = ::lseek(dma_buf, 0, SEEK_END);
        if (size < 0)
        {
            return std::unexpected(Error{std::error_code{errno, std::system_category()}});
        }
        PinnedDmaBuf entry{dma_buf, {}};
        if (auto created = c.create_buffer(static_cast<vk::DeviceSize>(size), {}, vk::MemoryPropertyFlagBits::eDeviceLocal, entry.buffer,
                                           {.dma_buf = dma_buf, .types = properties->memoryTypeBits});
            not created)
        {
            return created;
        }
        c.dma_bufs.push_back(std::move(entry));
        return {};
    }

    void VulkanDemosaic::unpin(int dma_buf)
    {
        Context& c = *context_;
        assert(not c.busy);
        auto const entry = std::ranges::find(c.dma_bufs, dma_buf, &PinnedDmaBuf::fd);
        assert(entry != c.dma_bufs.end());
        c.dma_bufs.erase(entry);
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
        c.pinned.erase(entry);
    }

    result<void> VulkanDemosaic::submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        return enqueue(frame, settings, out, nullptr);
    }

    result<void> VulkanDemosaic::submit(Frame const& frame, Settings const& settings, DmaBufImage const& out)
    {
        return enqueue(frame, settings, {}, &out);
    }

    result<void> VulkanDemosaic::admits(uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings) const
    {
        Context const& c = *context_;
        if (c.failed.code)
        {
            return std::unexpected(c.failed);
        }
        auto admitted = admit(pixel_format, width, height, settings);
        if (not admitted)
        {
            return std::unexpected(admitted.error());
        }
        return c.route(*admitted, width, height, settings).transform([](Route const&) {});
    }

    result<void> VulkanDemosaic::enqueue(Frame const& frame, Settings const& settings, std::span<uint8_t> out, DmaBufImage const* image)
    {
        Context& c = *context_;
        if (c.failed.code)
        {
            return std::unexpected(c.failed);
        }
        assert(not c.busy);

        auto admitted = admit(frame, settings);
        if (not admitted)
        {
            return std::unexpected(admitted.error());
        }
        uint32_t const width = frame.width;
        uint32_t const height = frame.height;
        auto routed = c.route(*admitted, width, height, settings);
        if (not routed)
        {
            return std::unexpected(routed.error());
        }
        Route const& route = *routed;
        if (not image and out.size() < admitted->bytes)
        {
            return make_unexpected(Errc::out_of_range);
        }
        Layout const layout = admitted->format.layout;
        Output const output = admitted->target.output;
        std::size_t const row = row_bytes(output, width);
        PinnedDmaBuf const* dma_buf = nullptr;
        if (image)
        {
            if (output == Output::ycbcr420)
            {
                return make_unexpected(Errc::not_implemented);
            }
            auto const found = std::ranges::find(c.dma_bufs, image->fd, &PinnedDmaBuf::fd);
            assert(found != c.dma_bufs.end());
            dma_buf = &*found;
            vk::DeviceSize const size = dma_buf->buffer.size;
            if (image->offset % 4 != 0 or image->pitch % 4 != 0 or image->pitch < row or image->pitch > size or image->offset > size
                or image->offset + image->pitch * (height - 1) + row > size)
            {
                return make_unexpected(Errc::out_of_range);
            }
        }
        Format const& format = admitted->format;
        std::size_t const line = line_bytes(format, width);
        std::size_t const stride = line + frame.padding_x;
        std::size_t const bytes = stride * (height - 1) + line;
        uint8_t const* const payload = frame.buffer.data();
        Pinned const* pinned_source = c.find(payload, bytes);
        Pinned const* pinned_target = nullptr;
        if (not image and reinterpret_cast<uintptr_t>(out.data()) % 2 == 0)
        {
            pinned_target = c.find(out.data(), admitted->bytes);
        }
        Interpolation const interpolation = settings.detail.interpolation;
        bool const bayer422 = route.bayer422;
        Bayer422Specialisation geometry{};
        if (bayer422)
        {
            if (stride % 4 != 0)
            {
                return refuse_422(Errc::not_implemented, interpolation, "rows a multiple of 4 bytes apart");
            }
            if (image and (image->offset % 16 != 0 or image->pitch % 16 != 0))
            {
                return refuse_422(Errc::not_implemented, interpolation, "a dma-buf offset and pitch multiple of 16");
            }
            if (reinterpret_cast<uintptr_t>(payload) % 4 != 0)
            {
                pinned_source = nullptr;
            }
            if (reinterpret_cast<uintptr_t>(out.data()) % 16 != 0)
            {
                pinned_target = nullptr;
            }
            std::array<uint32_t, 3> tiers = DIRECTIONAL_TIERS;
            if (interpolation == Interpolation::malvar_quad)
            {
                tiers = MALVAR_TIERS;
            }
            geometry = bayer422_specialisation(tiers, static_cast<uint32_t>(stride), format.red_x == 0, width, height, c.sms,
                                               settings.matrix != IDENTITY);
            if (format.depth == Depth::bits12)
            {
                geometry.word_depth = 12;
            }
            else if (format.depth == Depth::bits16)
            {
                geometry.word_depth = 16;
            }
            geometry.chroma_median = static_cast<vk::Bool32>(settings.detail.false_colour == FalseColour::median);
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
        if (format.depth == Depth::bits8)
        {
            k.depth = 0;
        }
        else if (format.depth == Depth::packed12)
        {
            k.depth = 2;
        }
        else if (alignment(format.depth) > 1)
        {
            k.depth = 3;
        }
        k.mask = full_scale(format.depth);
        k.red_x = static_cast<uint32_t>(format.red_x);
        k.red_y = static_cast<uint32_t>(format.red_y);
        Scaling const& scaling = route.scaling;
        std::ranges::copy(scaling.black, k.black.begin());
        k.white = scaling.white;
        k.factors = scaling.factors;
        std::ranges::copy(scaling.matrix, k.matrix.begin());
        if (settings.matrix != IDENTITY)
        {
            k.flags |= MIXING;
        }
        else if (plain(settings) and not encoded(settings.detail.interpolation))
        {
            k.flags |= DIRECT;
        }
        k.curve = curve_index(settings.curve, gamma_index(settings.gamma));
        if (settings.reverse_x)
        {
            k.flags |= REVERSE_X;
        }
        if (settings.reverse_y)
        {
            k.flags |= REVERSE_Y;
        }
        Kind const kind = route.kind;
        std::size_t const filter = route.filter;
        vk::Pipeline pipeline = route.pipeline;
        vk::Pipeline const differences = route.differences;
        if (route.half_greens)
        {
            k.flags |= HALF_GREENS;
        }
        if (bayer422)
        {
            auto const built = c.bayer422_pipeline(interpolation, geometry);
            if (not built)
            {
                return std::unexpected(built.error());
            }
            pipeline = *built;
        }
        vk::DeviceSize const greens = vk::DeviceSize{4} * width * height;
        if ((kind == Kind::mlri or differences) and c.greens.size < greens)
        {
            c.greens = {};
            if (auto created = c.create_buffer(greens, {}, vk::MemoryPropertyFlagBits::eDeviceLocal, c.greens); not created)
            {
                c.greens = {};
                return created;
            }
        }
        if (differences and c.differences.size < greens)
        {
            c.differences = {};
            if (auto created = c.create_buffer(greens, {}, vk::MemoryPropertyFlagBits::eDeviceLocal, c.differences); not created)
            {
                c.differences = {};
                return created;
            }
        }
        // Only gbtf's and mlri's pipelines read bindings 3 and 5, but every pipeline declares them. Only probes declare
        // binding 4.
        vk::Buffer greens_binding = *c.curves.buffer;
        if (*c.greens.buffer)
        {
            greens_binding = *c.greens.buffer;
        }
        vk::Buffer differences_binding = *c.curves.buffer;
        if (*c.differences.buffer)
        {
            differences_binding = *c.differences.buffer;
        }
        vk::Buffer probes_binding = *c.curves.buffer;
        if (*c.probes.buffer)
        {
            probes_binding = *c.probes.buffer;
        }
        uint32_t const tile_height = tile_height_of(kind, filter);
        k.source_layout = static_cast<uint32_t>(layout);
        k.target_layout = static_cast<uint32_t>(output);
        if (admitted->target.encoding != Encoding::rgb)
        {
            k.encode = transform_index(admitted->target.encoding, false);
        }
        Encoding decoding = Encoding::bt601;
        if (format.full_range)
        {
            decoding = Encoding::jfif;
        }
        k.decode = transform_index(decoding, true);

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
        k.target_pitch = static_cast<uint32_t>(row / 2);
        c.out = {};
        if (dma_buf)
        {
            target = &dma_buf->buffer;
            k.target_offset = static_cast<uint32_t>(image->offset / 2);
            k.target_pitch = static_cast<uint32_t>(image->pitch / 2);
            completion.target_pinned = true;
        }
        else if (pinned_target)
        {
            target = &pinned_target->buffer;
            k.target_offset = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(out.data()) - reinterpret_cast<uintptr_t>(target->data)) / 2);
            completion.target_pinned = true;
        }
        else
        {
            c.out = out.first(admitted->bytes);
        }

        std::array<vk::DescriptorBufferInfo, 6> const buffers{{
            {.buffer = *source->buffer, .range = vk::WholeSize},
            {.buffer = *target->buffer, .range = vk::WholeSize},
            {.buffer = *c.curves.buffer, .range = vk::WholeSize},
            {.buffer = greens_binding, .range = vk::WholeSize},
            {.buffer = probes_binding, .range = vk::WholeSize},
            {.buffer = differences_binding, .range = vk::WholeSize},
        }};
        std::array<vk::WriteDescriptorSet, 6> writes{};
        for (uint32_t i = 0; i < writes.size(); ++i)
        {
            writes[i] = {.dstSet = *c.set, .dstBinding = i, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eStorageBuffer,
                         .pBufferInfo = &buffers[i]};
        }
        if (not bayer422)
        {
            c.device.updateDescriptorSets(writes, nullptr);
        }

        if (auto begun = c.commands.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}); not begun)
        {
            return failure(begun.error());
        }
        if (*c.queries)
        {
            c.commands.resetQueryPool(*c.queries, 0, QUERIES);
            c.commands.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, *c.queries, 0);
        }
        uint32_t const columns = (width + TILE_WIDTH - 1) / TILE_WIDTH;
        uint32_t const rows = (height + tile_height - 1) / tile_height;
        // The walker's workgroups: WALKER_ROWS strips side by side, over a segment.
        std::array<uint32_t, 2> before{columns, rows};
        std::array<uint32_t, 2> last{columns, rows};
        if (kind == Kind::gbtf)
        {
            before = {(width + WALKER_COLUMNS * WALKER_ROWS - 1) / (WALKER_COLUMNS * WALKER_ROWS),
                      (height + WALKER_SEGMENT - 1) / WALKER_SEGMENT};
            if (not differences)
            {
                last = before;
            }
        }
        if (bayer422)
        {
            Bayer422Constants w{.source = source->address + k.source_offset,
                                .target = target->address + 2 * vk::DeviceSize{k.target_offset},
                                .width = width,
                                .height = height,
                                .target_pitch = k.target_pitch / 2,
                                .black = {static_cast<float>(scaling.black[0]), static_cast<float>(scaling.black[1]),
                                          static_cast<float>(scaling.black[2])},
                                .factors = {scaling.factors[0] / ONE, scaling.factors[1] / ONE, scaling.factors[2] / ONE},
                                .matrix = {}};
            if (geometry.mixing)
            {
                std::array<double, 9> m{};
                std::ranges::transform(scaling.matrix, m.begin(), [](int16_t q) { return q / 4096.0; });
                w.matrix = bayer422_matrix(interpolation, m, geometry.a_red);
            }
            c.commands.pushConstants<Bayer422Constants>(*c.bayer422_layout, vk::ShaderStageFlagBits::eCompute, 0, w);
            last = {(width / 2 + BAYER422_COLUMNS - 1) / BAYER422_COLUMNS, 3 * static_cast<uint32_t>(geometry.bands)};
        }
        else
        {
            c.commands.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *c.pipeline_layout, 0, *c.set, nullptr);
            c.commands.pushConstants<Constants>(*c.pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, k);
        }
        c.probed = 0;
        if (differences and guided(filter) and c.walker)
        {
            uint32_t const strip = 2 * WALKER_LANES - 4 * static_cast<uint32_t>(radius_of(filter));
            last = {(width + strip * GUIDED_ROWS - 1) / (strip * GUIDED_ROWS), (height + GUIDED_SEGMENT - 1) / GUIDED_SEGMENT};
        }
        if (*c.probes.buffer and not bayer422)
        {
            c.probed = std::size_t{columns} * rows * STAGES;
            std::memset(c.probes.data, 0, c.probed * sizeof(uint32_t));
        }
        if (kind == Kind::mlri)
        {
            c.commands.bindPipeline(vk::PipelineBindPoint::eCompute, *c.greens_pipeline);
            c.commands.dispatch(columns, rows, 1);
            vk::MemoryBarrier const greens{.srcAccessMask = vk::AccessFlagBits::eShaderWrite,
                                           .dstAccessMask = vk::AccessFlagBits::eShaderRead};
            c.commands.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eComputeShader, {},
                                       greens, nullptr, nullptr);
        }
        if (*c.queries)
        {
            c.commands.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *c.queries, 1);
        }
        if (differences)
        {
            c.commands.bindPipeline(vk::PipelineBindPoint::eCompute, differences);
            c.commands.dispatch(before[0], before[1], 1);
            vk::MemoryBarrier const written{.srcAccessMask = vk::AccessFlagBits::eShaderWrite,
                                            .dstAccessMask = vk::AccessFlagBits::eShaderRead};
            c.commands.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eComputeShader, {},
                                       written, nullptr, nullptr);
        }
        if (*c.queries)
        {
            c.commands.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *c.queries, 2);
        }
        c.commands.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
        c.commands.dispatch(last[0], last[1], 1);
        if (*c.queries)
        {
            c.commands.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *c.queries, 3);
        }
        if (dma_buf)
        {
            // Without the release, the image is undefined to the engine that reads the dma-buf next. The host reads no
            // image from it: only probes need the host barrier.
            vk::BufferMemoryBarrier const release{.srcAccessMask = vk::AccessFlagBits::eShaderWrite, .srcQueueFamilyIndex = c.family,
                                                  .dstQueueFamilyIndex = c.foreign, .buffer = *dma_buf->buffer.buffer,
                                                  .offset = image->offset, .size = image->pitch * (height - 1) + row};
            c.commands.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eBottomOfPipe, {}, nullptr,
                                       release, nullptr);
        }
        if (not dma_buf or c.probed > 0)
        {
            vk::MemoryBarrier const barrier{.srcAccessMask = vk::AccessFlagBits::eShaderWrite, .dstAccessMask = vk::AccessFlagBits::eHostRead};
            c.commands.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eHost, {}, barrier, nullptr,
                                       nullptr);
        }
        if (auto ended = c.commands.end(); not ended)
        {
            return failure(ended.error());
        }

        if (auto reset = c.device.resetFences(*c.fence); not reset)
        {
            return failure(reset.error());
        }
        vk::SubmitInfo const submission{.commandBufferCount = 1, .pCommandBuffers = &*c.commands};
        if (auto submitted = c.queue.submit(submission, *c.fence); not submitted)
        {
            return failure(submitted.error());
        }
        c.busy = true;
        c.greens_ran = kind == Kind::mlri;
        c.filter_ran = static_cast<bool>(differences);
        c.completion = completion;
        return {};
    }

    result<Completion> VulkanDemosaic::wait(nanoseconds timeout)
    {
        Context& c = *context_;
        assert(c.busy);
        uint64_t const limit = static_cast<uint64_t>(std::max(timeout.count(), int64_t{0}));
        vk::Result const waited = c.device.waitForFences(*c.fence, vk::True, limit);
        if (waited == vk::Result::eTimeout)
        {
            return make_unexpected(Errc::timeout);
        }
        if (waited != vk::Result::eSuccess)
        {
            c.failed = failure(waited).error();
            return std::unexpected(c.failed);
        }
        c.busy = false;

        Completion completion = c.completion;
        if (*c.queries)
        {
            auto const elapsed = [&](uint64_t from, uint64_t to)
            {
                return nanoseconds{std::llround(static_cast<double>((to - from) & c.tick_mask) * c.tick)};
            };
            std::array<uint64_t, QUERIES> ticks{};
            vk::Result const got = c.queries.getResults(0, QUERIES, sizeof(ticks), ticks.data(), sizeof(uint64_t),
                                                        vk::QueryResultFlagBits::e64);
            if (got == vk::Result::eSuccess)
            {
                completion.dispatch = elapsed(ticks[0], ticks[3]);
                if (c.greens_ran)
                {
                    completion.greens = elapsed(ticks[0], ticks[1]);
                }
                if (c.filter_ran)
                {
                    completion.filter = elapsed(ticks[2], ticks[3]);
                }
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

    result<void> VulkanDemosaic::enable_probes()
    {
        Context& c = *context_;
        assert(not c.busy);
        if (not c.shader_clock)
        {
            return make_unexpected(Errc::not_implemented);
        }
        if (*c.probes.buffer)
        {
            return {};
        }
        vk::DeviceSize const columns = (c.max_width + TILE_WIDTH - 1) / TILE_WIDTH;
        vk::DeviceSize const workgroups = columns * ((c.max_height + TILE_HEIGHT - 1) / TILE_HEIGHT);
        vk::MemoryPropertyFlags const visible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
        if (auto created = c.create_buffer(workgroups * STAGES * sizeof(uint32_t), visible, vk::MemoryPropertyFlagBits::eHostCached,
                                           c.probes);
            not created)
        {
            c.probes = {};
            return created;
        }
        if (auto created = c.create_pipelines(DEMOSAIC_PROBES_SPIRV); not created)
        {
            c.probes = {};
            return created;
        }
        return {};
    }

    std::span<uint32_t const> VulkanDemosaic::probes() const
    {
        Context const& c = *context_;
        assert(not c.busy);
        return {reinterpret_cast<uint32_t const*>(c.probes.data), c.probed};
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

    result<std::vector<PipelineStatistics>> VulkanDemosaic::statistics() const
    {
        Context const& c = *context_;
        if (not c.executable_properties)
        {
            return make_unexpected(Errc::not_implemented);
        }
        std::vector<PipelineStatistics> all;
        if (not c.sm_builtins.empty())
        {
            all.push_back({"device", c.sm_builtins});
        }
        auto const add = [&](std::string name, vk::raii::Pipeline const& pipeline) -> result<void>
        {
            if (not *pipeline)
            {
                return {};
            }
            auto const executables = c.device.getPipelineExecutablePropertiesKHR({.pipeline = *pipeline});
            if (not executables)
            {
                return failure(executables.error());
            }
            for (uint32_t i = 0; i < executables->size(); ++i)
            {
                auto const statistics = c.device.getPipelineExecutableStatisticsKHR({.pipeline = *pipeline, .executableIndex = i});
                if (not statistics)
                {
                    return failure(statistics.error());
                }
                PipelineStatistics entry{name, {}};
                for (vk::PipelineExecutableStatisticKHR const& statistic : *statistics)
                {
                    double value = 0.0;
                    switch (statistic.format)
                    {
                        case vk::PipelineExecutableStatisticFormatKHR::eBool32:  { value = statistic.value.b32; break; }
                        case vk::PipelineExecutableStatisticFormatKHR::eInt64:   { value = static_cast<double>(statistic.value.i64); break; }
                        case vk::PipelineExecutableStatisticFormatKHR::eUint64:  { value = static_cast<double>(statistic.value.u64); break; }
                        case vk::PipelineExecutableStatisticFormatKHR::eFloat64: { value = statistic.value.f64; break; }
                    }
                    entry.values.emplace_back(statistic.name.data(), value);
                }
                all.push_back(std::move(entry));
            }
            return {};
        };
        std::array<std::pair<char const*, vk::raii::Pipeline const*>, 5> const extra{{
            {"mlri greens", &c.greens_pipeline},
            {"gbtf differences", &c.gbtf_differences_pipeline},
            {"mlri differences", &c.mlri_differences_pipeline},
            {"malvar differences", &c.malvar_differences_pipeline},
            {"copy only", &c.copy_pipeline},
        }};
        for (auto const& [name, pipeline] : extra)
        {
            if (auto added = add(name, *pipeline); not added)
            {
                return std::unexpected(added.error());
            }
        }
        for (std::size_t i = 0; i < c.bayer422_pipelines.size(); ++i)
        {
            Bayer422Specialisation const& from = c.bayer422_pipelines[i].specialisation;
            char const* interpolation = "directional";
            if (i >= 12)
            {
                interpolation = "malvar_quad";
            }
            char const* colour = "blue";
            if (from.a_red)
            {
                colour = "red";
            }
            std::string name = std::format("{} {} bytes per row, {} at the top left, {} bands of {}, {} and {} quad rows",
                                           interpolation, from.row_bytes, colour, from.bands, from.segments[0], from.segments[1],
                                           from.segments[2]);
            if (from.odd)
            {
                name += ", odd";
            }
            if (from.mixing)
            {
                name += ", matrix";
            }
            if (from.word_depth != 0)
            {
                name += std::format(", {}-bit samples in 16-bit words", from.word_depth);
            }
            if (from.chroma_median)
            {
                name += ", chroma median";
            }
            if (auto added = add(name, c.bayer422_pipelines[i].pipeline); not added)
            {
                return std::unexpected(added.error());
            }
        }
        std::array<char const*, KINDS> const kinds{"malvar", "gbtf", "mlri"};
        for (std::size_t i = 0; i < c.pipelines.size(); ++i)
        {
            std::size_t const filter = i / KINDS;
            std::string name = kinds[i % KINDS];
            if (filter > 0 and i % KINDS == static_cast<std::size_t>(Kind::gbtf))
            {
                name = "filter";
            }
            if (filter == 0)
            {
                name += " none";
            }
            else if (filter == GUIDED)
            {
                name += " guided";
            }
            else if (filter == GUIDED_THREE)
            {
                name += " guided 3x3";
            }
            else
            {
                name += " median";
            }
            if (auto added = add(name, c.pipelines[i]); not added)
            {
                return std::unexpected(added.error());
            }
        }
        return all;
    }

    void VulkanDemosaic::copy_only(bool enabled)
    {
        assert(not context_->busy);
        context_->copy_only = enabled;
    }
}
