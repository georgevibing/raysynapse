from pathlib import Path
from shutil import copy2

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy


MODULES = ("assets", "animation", "materials", "text", "sound", "editor", "device")


class RaySynapse(ConanFile):
    name = "raysynapse"
    version = "0.1.0-alpha.8"
    license = "MIT"
    url = "https://github.com/georgevibing/raysynapse"
    description = "C++23 rendering core with optional static libraries for games and tools"
    settings = "os", "arch", "compiler", "build_type"
    options = {name: [True, False] for name in (*MODULES, "material_json", "fPIC")}
    default_options = {name: False for name in (*MODULES, "material_json")}
    default_options["fPIC"] = True

    def export_sources(self):
        # Build from the same checkout as the recipe, including in an extracted release.
        root = Path(self.recipe_folder).parents[1]
        for name in ("CMakeLists.txt", "LICENSE", "NOTICES.md"):
            copy2(root / name, self.export_sources_folder)
        copy(self, "*", src=str(root / "engine"),
             dst=str(Path(self.export_sources_folder) / "engine"))

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if any(self.options.get_safe(name) for name in MODULES):
            self.package_type = "static-library"
        else:
            self.package_type = "header-library"
            self.options.rm_safe("fPIC")

    def requirements(self):
        self.requires("glm/1.0.3", transitive_headers=True, transitive_libs=True)
        if self.options.editor or self.options.material_json:
            self.requires("nlohmann_json/3.12.0", transitive_headers=True)
        if self.options.text:
            self.requires("stb/cci.20261021", visible=False)

    def validate(self):
        check_min_cppstd(self, 23)
        if self.options.device and self.settings.os not in ("Windows", "Emscripten"):
            raise ConanInvalidConfiguration("device requires Windows D3D12 or Emscripten WebGPU")
        if self.options.material_json and not self.options.materials:
            raise ConanInvalidConfiguration("material_json requires materials=True")

    def layout(self):
        self.folders.root = "../.."
        cmake_layout(self)

    def generate(self):
        CMakeDeps(self).generate()
        tc = CMakeToolchain(self)
        tc.variables["BUILD_TESTING"] = False
        tc.variables["RAYSYNAPSE_INSTALL"] = True
        tc.variables["RAYSYNAPSE_PACKAGE_VERSION"] = str(self.version)
        tc.variables["FETCHCONTENT_FULLY_DISCONNECTED"] = True
        for name in MODULES:
            tc.variables[f"ENGINE_BUILD_{name.upper()}"] = bool(self.options.get_safe(name))
        tc.variables["ENGINE_MATERIAL_JSON"] = bool(self.options.material_json)
        if self.options.text:
            include = self.dependencies["stb"].cpp_info.includedirs[0]
            tc.variables["STB_TRUETYPE_INCLUDE_DIR"] = Path(include).as_posix()
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        CMake(self).install()
        for name in ("LICENSE", "NOTICES.md"):
            copy(self, name, src=self.source_folder, dst=str(Path(self.package_folder) / "licenses"))
        if self.options.sound:
            copy(self, "LICENSE.txt", src=str(Path(self.source_folder) / "engine/sound/third-party"),
                 dst=str(Path(self.package_folder) / "licenses/sound"))

    def package_info(self):
        # Use the SDK's exported targets, component checks and shader staging helpers.
        self.cpp_info.set_property("cmake_find_mode", "none")
        self.cpp_info.set_property("cmake_file_name", "RaySynapse")
        self.cpp_info.builddirs = ["lib/cmake/RaySynapse"]
