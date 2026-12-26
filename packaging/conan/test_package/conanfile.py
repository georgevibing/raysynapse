import os

from conan import ConanFile
from conan.tools.build import can_run
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout


class TestInstalledRaySynapse(ConanFile):
    settings = "os", "arch", "compiler", "build_type"

    def requirements(self):
        self.requires(self.tested_reference_str)

    def layout(self):
        cmake_layout(self, build_folder="../../../out/conan/test")

    def generate(self):
        CMakeDeps(self).generate()
        tc = CMakeToolchain(self)
        tc.user_presets_path = False
        sdk = self.dependencies["raysynapse"]
        tc.variables["EXPECTED_VERSION"] = str(sdk.ref.version)
        options = sdk.options
        components = ["render"]
        for name in ("assets", "animation", "materials", "text", "shaping", "sound", "input", "save", "navigation", "physics",
                     "editor", "device"):
            if options.get_safe(name):
                components.append(name)
        if options.assets:
            components.append("assets-stream")
            if options.animation:
                components.append("stage")
        if options.materials and (options.editor or options.material_json):
            components.append("material-io")
            if options.editor:
                components.append("material-editor")
        tc.variables["EXPECTED_COMPONENTS"] = ";".join(components)
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def test(self):
        if can_run(self):
            exe = os.path.join(self.cpp.build.bindirs[0], "check-sdk")
            self.run(exe, env="conanrun")
