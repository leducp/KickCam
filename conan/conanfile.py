from conan import ConanFile


class KickcamDev(ConanFile):
    """Local development conanfile -- installs dependencies based on build options.

    Options mirror those in scripts/configure.sh and CMakeLists.txt.
    setup_build.sh passes them via -o when calling conan install.
    """
    settings = "os", "compiler", "build_type", "arch"

    options = {
        "unit_tests": [True, False],
        "tools": [True, False],
    }
    default_options = {
        "unit_tests": False,
        "tools": False,
    }

    generators = "CMakeDeps"

    def requirements(self):
        self.requires("tinyxml2/11.0.0")
        self.requires("zlib/[>=1.2.11 <2]")
        if self.options.unit_tests:
            self.requires("gtest/1.15.0")
        if self.options.tools:
            self.requires("argparse/3.2")

    def configure(self):
        if self.options.unit_tests:
            self.options["gtest"].build_gmock = True
