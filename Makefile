# GNU Make targets for the RaySynapse developer preview.
# Run C++ targets from a C++23 developer shell with CMake and your chosen generator.
.DEFAULT_GOAL := help
.PHONY: help build core portable example lights test check viewer viewer-capture viewer-web serve clean night-line night-line-web

BUILD ?= out
GENERATOR ?= Ninja
PORT ?= 8080
QUALITY ?= standard
CONFIG ?= core

generator := $(if $(GENERATOR),-G "$(GENERATOR)")
release := $(generator) -DCMAKE_BUILD_TYPE=Release
# Absolute forward-slash path to the station pack, resolved by Node so native
# Windows make, MSYS make and Linux make agree. Expanded only by game recipes.
station_pack = $(shell node -p "require('node:path').resolve(process.argv[1]).split(require('node:path').sep).join('/')" "$(BUILD)/night-line/night-line.pack")

help: ## List commands and common options
	@node -e "require('node:fs').readFileSync(process.argv[1],'utf8').split(/\r?\n/).map((l) => l.match(/^([\w-]+):.*?## (.+)/)).filter(Boolean).forEach((m) => console.log('  make ' + m[1].padEnd(16) + m[2]))" "$(firstword $(MAKEFILE_LIST))"

build: core ## Alias for make core

core: ## Build and test the C++23 CPU render core without a GPU
	cmake -S . -B "$(BUILD)/core" $(release) -DBUILD_TESTING=ON
	cmake --build "$(BUILD)/core" --config Release
	ctest --test-dir "$(BUILD)/core" -C Release --output-on-failure --no-tests=error

portable: ## Build and test CPU core, assets, animation and materials without a GPU
	cmake -S . -B "$(BUILD)/portable" $(release) -DBUILD_TESTING=ON -DENGINE_BUILD_TEXT=ON -DENGINE_BUILD_ASSETS=ON -DENGINE_BUILD_ANIMATION=ON -DENGINE_BUILD_MATERIALS=ON
	cmake --build "$(BUILD)/portable" --config Release
	ctest --test-dir "$(BUILD)/portable" -C Release --output-on-failure --no-tests=error

example: ## Prepare a triangle and Pocket Cosmos on the CPU
	cmake -S examples/first-frame -B "$(BUILD)/first-frame" $(release)
	cmake --build "$(BUILD)/first-frame" --config Release
	node -e "const fs = require('node:fs'), cp = require('node:child_process'), p = require('node:path'), d = process.argv[1], exe = ['first-frame', 'first-frame.exe', p.join('Release', 'first-frame.exe')].map((n) => p.join(d, n)).find((f) => fs.existsSync(f)); if (!exe) process.exit(1); cp.execFileSync(exe, { stdio: 'inherit' })" "$(BUILD)/first-frame"
	ctest --test-dir "$(BUILD)/first-frame" -C Release -V --no-tests=error

lights: ## Compare tiled, clustered and overflow light IDs without a GPU
	cmake -S examples/light-selection -B "$(BUILD)/light-selection" $(release)
	cmake --build "$(BUILD)/light-selection" --config Release
	ctest --test-dir "$(BUILD)/light-selection" -C Release -V --no-tests=error

test: ## Run the tool, example and release Node tests without a GPU
	node --test "tools/boundary.test.mjs" "tools/dev.test.mjs" "examples/starter/*.test.mjs" "examples/game/input.test.mjs" "examples/game/measure/*.test.mjs" "tools/particle-batch.test.mjs" "examples/particle-lab/*.test.mjs" "examples/model-viewer/*.test.mjs" "examples/night-line/*.test.mjs" "examples/last-coal/review/*.test.mjs" "examples/last-coal/surfaces/*.test.mjs" "examples/model-viewer/metrics/*.test.mjs" "examples/model-viewer/finish-probe/*.test.mjs"
	node --test website/release.test.mjs

check: core example lights lab-test test ## Check the CPU core, both examples, viewer and release metadata

viewer: ## Build the Windows D3D12 model viewer into out/viewer/player
	cmake -S examples/model-viewer -B "$(BUILD)/viewer" $(release)
	cmake --build "$(BUILD)/viewer" --config Release

.PHONY: orbit orbit-web orbit-serve
orbit: ## Build Tidal Relay for D3D12 and test its spawn and collision rules
	cmake -S examples/orbit -B "$(BUILD)/orbit" $(release)
	cmake --build "$(BUILD)/orbit" --config Release
	ctest --test-dir "$(BUILD)/orbit" -C Release --output-on-failure --no-tests=error

orbit-web: ## Build Tidal Relay for WebGPU
	emcmake cmake -S examples/orbit -B "$(BUILD)/orbit-web" $(release)
	cmake --build "$(BUILD)/orbit-web" --config Release

orbit-serve: ## Serve the built Tidal Relay player on loopback with PORT=8080
	node website/serve.mjs $(PORT) "$(BUILD)/orbit-web/player"

.PHONY: relay-models relay relay-web relay-serve
relay-models: ## Generate Relay's editable Blender keys and compile both rigs
	node examples/relay/build.mjs "$(BUILD)/relay-models"

relay: relay-models ## Build Relay for Windows D3D12 and compare animation with the authored poses
	cmake -S examples/relay -B "$(BUILD)/relay" $(release) -DRELAY_MODELS:PATH="$(abspath $(BUILD))/relay-models"
	cmake --build "$(BUILD)/relay" --config Release
	ctest --test-dir "$(BUILD)/relay" -C Release --output-on-failure --no-tests=error

relay-web: relay-models ## Build Relay for Chromium WebGPU
	emcmake cmake -S examples/relay -B "$(BUILD)/relay-web" $(release) -DRELAY_MODELS:PATH="$(abspath $(BUILD))/relay-models"
	cmake --build "$(BUILD)/relay-web" --config Release

relay-serve: ## Serve the built Relay WebGPU player on loopback with PORT=8080
	node examples/relay/serve.mjs "$(BUILD)/relay-web/player" "$(PORT)"

night-line: viewer ## Build the Blender railway hall and open it on Windows
	node examples/night-line/build.mjs --out "$(BUILD)/night-line"
	"$(BUILD)/viewer/player/model-viewer.exe" "$(BUILD)/night-line/night-line.pack" --stage examples/night-line/night-line.stage --studio

night-line-web: viewer-web ## Build Night Line for WebGPU, then open the printed ?stage link
	node examples/night-line/build.mjs --out "$(BUILD)/night-line" --player "$(BUILD)/viewer-web/player"
	$(MAKE) serve BUILD="$(BUILD)" PORT="$(PORT)"

viewer-capture: OUTPUT ?= $(BUILD)/viewer-capture.png
viewer-capture: ## Save a PNG from the built Windows viewer with OUTPUT and QUALITY
	node -e "const fs = require('node:fs'), cp = require('node:child_process'), p = require('node:path'), out = p.resolve(process.argv[2]); fs.mkdirSync(p.dirname(out), { recursive: true }); cp.execFileSync(p.resolve(process.argv[1]), ['--capture', out, '--quality', process.argv[3]], { stdio: 'inherit' })" "$(BUILD)/viewer/player/model-viewer.exe" "$(OUTPUT)" "$(QUALITY)"

viewer-web: ## Build the Emscripten WebGPU model viewer into out/viewer-web/player
	emcmake cmake -S examples/model-viewer -B "$(BUILD)/viewer-web" $(release)
	cmake --build "$(BUILD)/viewer-web" --config Release

serve: ## Serve the built WebGPU model viewer on loopback with PORT=8080
	node examples/model-viewer/serve.mjs "$(BUILD)/viewer-web/player" "$(PORT)"

clean: ## Clean one configured CMake build under BUILD with CONFIG=core, portable, lod, weather, viewer or game
	cmake --build "$(BUILD)/$(CONFIG)" --target clean

.PHONY: lod weather game game-web game-serve
lod: ## Build the CPU level of detail example and run its test
	cmake -S examples/lod -B "$(BUILD)/lod" $(release)
	cmake --build "$(BUILD)/lod" --config Release
	ctest --test-dir "$(BUILD)/lod" -C Release --output-on-failure --no-tests=error

weather: ## Build the CPU weather example and run its test
	cmake -S examples/weather -B "$(BUILD)/weather" $(release)
	cmake --build "$(BUILD)/weather" --config Release
	ctest --test-dir "$(BUILD)/weather" -C Release --output-on-failure --no-tests=error

game: ## Pack Night Line and build the native game into BUILD/game/player
	node examples/night-line/build.mjs --out "$(BUILD)/night-line"
	cmake -S examples/game -B "$(BUILD)/game" $(release) "-DSTATION_PACK:FILEPATH=$(station_pack)"
	cmake --build "$(BUILD)/game" --config Release
	ctest --test-dir "$(BUILD)/game" -C Release --output-on-failure --no-tests=error

game-web: ## Pack Night Line and build the WebGPU game into BUILD/game-web/player
	node examples/night-line/build.mjs --out "$(BUILD)/night-line"
	emcmake cmake -S examples/game -B "$(BUILD)/game-web" $(release) "-DSTATION_PACK:FILEPATH=$(station_pack)"
	cmake --build "$(BUILD)/game-web" --config Release

game-serve: ## Serve the built WebGPU game on loopback with PORT=8080
	node website/serve.mjs $(PORT) "$(BUILD)/game-web/player"

.PHONY: coal coal-web coal-serve site docs
coal: ## Build the Windows fire example and test its CPU contracts
	cmake -S examples/last-coal -B "$(BUILD)/coal-native" $(release)
	cmake --build "$(BUILD)/coal-native" --config Release
	ctest --test-dir "$(BUILD)/coal-native" -C Release --output-on-failure --no-tests=error

coal-web: ## Build the WebGPU fire example with Emscripten and Slang
	emcmake cmake -S examples/last-coal -B "$(BUILD)/coal-web" -G Ninja -DCMAKE_BUILD_TYPE=Release
	cmake --build "$(BUILD)/coal-web"

coal-serve: coal-web ## Try the live fire on localhost (override PORT)
	node website/serve.mjs $(PORT) "$(BUILD)/coal-web/player"

.PHONY: moving-contact
moving-contact: ## Sweep a particle against a two-joint skinned triangle
	cmake -S examples/moving-contact -B "$(BUILD)/moving-contact" $(release)
	cmake --build "$(BUILD)/moving-contact" --config Release
	ctest --test-dir "$(BUILD)/moving-contact" -C Release --output-on-failure --no-tests=error

.PHONY: particle-lab particle-lab-web lab-test
lab-test: ## Run the native particle replay without a GPU
	cmake -S examples/particle-lab -B "$(BUILD)/lab-test" $(release)
	cmake --build "$(BUILD)/lab-test" --config Release
	ctest --test-dir "$(BUILD)/lab-test" -C Release --output-on-failure --no-tests=error

particle-lab-web: ## Build the particle editor with Emscripten and Slang
	emcmake cmake -S examples/particle-lab -B "$(BUILD)/particle-lab" -G Ninja -DCMAKE_BUILD_TYPE=Release
	cmake --build "$(BUILD)/particle-lab"

particle-lab: particle-lab-web ## Open the printed localhost link to edit particles
	node website/serve.mjs $(PORT) "$(BUILD)/particle-lab/player"

site: coal-web particle-lab-web game-web orbit-web viewer-web ## Build the WebGPU games, Studio, flights and searchable documentation
	emcmake cmake -S examples/worlds -B out/flight -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
	cmake --build out/flight
	node website/build.mjs
	node --test website/site.test.mjs

docs: site ## Serve the site at http://127.0.0.1:8080/ (override PORT)
	node website/serve.mjs $(PORT)
