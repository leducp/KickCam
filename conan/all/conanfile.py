from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMakeToolchain, CMakeDeps, CMake, cmake_layout
from conan.tools.files import copy
import os

required_conan_version = ">=2.10.0"


class KickcamRecipe(ConanFile):
    name = "kickcam"
    license = "CeCILL-C"
    url = "https://github.com/leducp/KickCam"
    description = "Lean C++ camera library: GigE Vision through GenICam XML, plus V4L2, RealSense and Player One on Linux; frames into caller-owned buffers"
    topics = ("camera", "gige-vision", "genicam", "machine-vision")
    package_type = "library"
    settings = "os", "compiler", "build_type", "arch"
    options = {"shared": [True, False], "fPIC": [True, False], "jpeg": [True, False], "vulkan": [True, False]}
    default_options = {"shared": False, "fPIC": True, "jpeg": True, "vulkan": False}

    def export_sources(self):
        root = os.path.abspath(os.path.join(self.recipe_folder, "../.."))
        copy(self, "CMakeLists.txt", src=root, dst=self.export_sources_folder)
        copy(self, "include/*", src=root, dst=self.export_sources_folder)
        copy(self, "src/*", src=root, dst=self.export_sources_folder)
        copy(self, "cmake/*", src=root, dst=self.export_sources_folder)
        copy(self, "LICENSE", src=root, dst=self.export_sources_folder)

    def requirements(self):
        self.requires("tinyxml2/11.0.0")
        self.requires("zlib/[>=1.2.11 <2]")
        if self.options.jpeg:
            self.requires("libjpeg-turbo/3.1.3")
        # Headers only, used by the library's sources: consumers need none of it.
        if self.options.get_safe("vulkan"):
            self.requires("vulkan-headers/1.4.357.0", visible=False)

    def build_requirements(self):
        if self.options.get_safe("vulkan"):
            self.tool_requires("glslang/1.4.357.0", options={"enable_optimizer": False})

    def config_options(self):
        # libjpeg-turbo's assembly refuses the universal macOS builds.
        if self.settings.os == "Macos":
            self.options.jpeg = False
        if self.settings.os != "Linux":
            del self.options.vulkan

    def configure(self):
        if self.options.get_safe("shared"):
            self.options.rm_safe("fPIC")

    def layout(self):
        cmake_layout(self)

    def validate(self):
        if self.settings.compiler.get_safe("cppstd"):
            check_min_cppstd(self, 23)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["BUILD_UNIT_TESTS"] = "OFF"
        tc.cache_variables["ENABLE_TSAN"] = "OFF"
        tc.cache_variables["ENABLE_JPEG"] = "ON" if self.options.jpeg else "OFF"
        tc.cache_variables["BUILD_VULKAN"] = "OFF"
        if self.options.get_safe("vulkan"):
            tc.cache_variables["BUILD_VULKAN"] = "ON"
        tc.generate()
        deps = CMakeDeps(self)
        deps.generate()
        # The shader compiler runs on the build machine, also when cross-compiling; CMake looks for it there.
        if self.options.get_safe("vulkan"):
            glslang = os.path.join(self.dependencies.build["glslang"].package_folder, "bin")
            copy(self, "glslang", glslang, os.path.join(self.build_folder, "glslang"))

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", src=self.source_folder,
             dst=os.path.join(self.package_folder, "licenses"))
        copy(self, "*.h", src=os.path.join(self.source_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))
        # version.h is generated into the build tree (cmake/version.cmake),
        # not committed under include/ -- package it from there.
        copy(self, "kickcam/version.h", src=os.path.join(self.build_folder, "generated"),
             dst=os.path.join(self.package_folder, "include"))
        copy(self, "*.a", src=self.build_folder,
             dst=os.path.join(self.package_folder, "lib"), keep_path=False)
        copy(self, "*.lib", src=self.build_folder,
             dst=os.path.join(self.package_folder, "lib"), keep_path=False)

    def package_info(self):
        self.cpp_info.libs = ["kickcam"]
        # The Vulkan loader is opened at run time.
        if self.options.get_safe("vulkan"):
            self.cpp_info.system_libs = ["dl"]
