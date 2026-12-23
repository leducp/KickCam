import os

from conan import ConanFile
from conan.tools.files import copy


class KickcamDev(ConanFile):
    """Local development conanfile -- installs dependencies based on build options.

    Options mirror those in scripts/configure.sh and CMakeLists.txt.
    setup_build.sh passes them via -o when calling conan install.
    """
    settings = "os", "compiler", "build_type", "arch"

    options = {
        "unit_tests": [True, False],
        "tools": [True, False],
        "viewer": [True, False],
        "vulkan": [True, False],
        "jpeg": [True, False],
    }
    default_options = {
        "unit_tests": False,
        "tools": False,
        "viewer": False,
        "vulkan": False,
        "jpeg": True,
    }

    generators = "CMakeDeps"

    def config_options(self):
        # libjpeg-turbo's assembly refuses the universal macOS builds.
        if self.settings.os == "Macos":
            self.options.jpeg = False

    def requirements(self):
        self.requires("tinyxml2/11.0.0")
        self.requires("zlib/[>=1.2.11 <2]")
        if self.options.unit_tests:
            self.requires("gtest/1.15.0")
        if self.options.tools or self.options.viewer:
            self.requires("argparse/3.2")
        if self.options.viewer:
            self.requires("imgui/1.92.6")
            self.requires("stb/cci.20240531")
        if self.options.jpeg:
            self.requires("libjpeg-turbo/3.1.3")
        if self.options.vulkan:
            self.requires("vulkan-headers/1.4.357.0")

    def build_requirements(self):
        if self.options.vulkan:
            self.tool_requires("glslang/1.4.357.0", options={"enable_optimizer": False})

    def configure(self):
        if self.options.unit_tests:
            self.options["gtest"].build_gmock = True

    def generate(self):
        # The imgui package ships its platform and renderer backends as sources.
        if self.options.viewer:
            bindings = os.path.join(self.dependencies["imgui"].package_folder, "res", "bindings")
            for backend in ("imgui_impl_glfw*", "imgui_impl_opengl3*"):
                copy(self, backend, bindings, os.path.join(self.generators_folder, "imgui_backends"))
            # kickcam_ui embeds and shows the licences of what it links.
            for dependency in self.dependencies.host.values():
                copy(self, "*", os.path.join(dependency.package_folder, "licenses"),
                     os.path.join(self.generators_folder, "licences", dependency.ref.name))
        # The shader compiler runs on the build machine, also when cross-compiling.
        if self.options.vulkan:
            glslang = os.path.join(self.dependencies.build["glslang"].package_folder, "bin")
            copy(self, "glslang", glslang, os.path.join(self.generators_folder, "glslang"))
