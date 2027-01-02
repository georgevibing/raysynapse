# GNU Make targets. Run make start for the menu. Compilers are found by make start and
# ./dev. For the targets below use a C++23 developer shell with CMake and Ninja.
.DEFAULT_GOAL := help

BUILD ?= out
GENERATOR ?= Ninja
PORT ?= 8080
QUALITY ?= standard
CONFIG ?= core

generator := $(if $(GENERATOR),-G "$(GENERATOR)")
release := $(generator) -DCMAKE_BUILD_TYPE=Release
dev := node tools/dev.mjs
web_port = --web --port $(PORT)
# Absolute forward-slash path to the station pack, resolved by Node so native
# Windows make, MSYS make and Linux make agree. Expanded only by game recipes.
station_pack = $(shell node -p "require('node:path').resolve(process.argv[1]).split(require('node:path').sep).join('/')" "$(BUILD)/night-line/night-line.pack")

# $(call build,folder under BUILD,source,flags,wrapper)
define build
	$(4) cmake -S $(2) -B "$(BUILD)/$(1)" $(release) $(3)
	cmake --build "$(BUILD)/$(1)" --config Release
endef
# $(call ctest,folder under BUILD,output option)
define ctest
	ctest --test-dir "$(BUILD)/$(1)" -C Release $(or $(2),--output-on-failure) --no-tests=error
endef

##@ Every day
.PHONY: start new check test lint setup help help-all
start: ## Open the menu to play, build and test. Skip it with GAME=orbit, and WEB=1 for the browser
	@$(dev) $(or $(GAME),start) $(if $(and $(GAME),$(WEB)),$(web_port))

new: ## Create your own game with DIR=../my-game
	@$(dev) new "$(or $(DIR),../my-game)"

check: core example lights lab-test test ## Run the contribution suite, including device contracts and the Hills build on Windows
ifeq ($(OS),Windows_NT)
check: core_options = -DRAYSYNAPSE_BUILD_DEVICE=ON
check: hills
endif

test: ## Run the tool, example and release Node tests. No compiler or GPU
	node --test examples/installed/preflight.test.mjs examples/light-room/room.test.mjs examples/sponza-gi/prepare.test.mjs examples/sponza-gi/reference.test.mjs examples/sponza-gi/recovery.test.mjs
	node tools/run-tests.mjs "raysynapse/device/d3d12/*.test.mjs" "examples/kit-check/*.test.mjs" "examples/kit-check/upscaling/*.test.mjs" "examples/worlds/*.test.mjs" "tests/*.test.mjs" "tools/*.test.mjs" "tools/launcher/*.test.mjs" "examples/starter/*.test.mjs" "packages/create-raysynapse/*.test.mjs" "packages/raysynapse/*.test.mjs" "examples/game/input.test.mjs" "examples/game/measure/*.test.mjs" "examples/particle-lab/*.test.mjs" "examples/model-viewer/*.test.mjs" "examples/night-line/*.test.mjs" "examples/orbit/*.test.mjs" "examples/last-coal/review/*.test.mjs" "examples/last-coal/surfaces/*.test.mjs" "examples/model-viewer/metrics/*.test.mjs" "examples/model-viewer/finish-probe/*.test.mjs"
	node tools/run-tests.mjs packaging/release.test.mjs

lint: ## Check scripts and documentation links
	node tools/lint.mjs

setup: ## Install the Node packages for importing models and checking the guides
	pnpm install --frozen-lockfile

help: ## Show these commands
	@node tools/make-help.mjs "$(firstword $(MAKEFILE_LIST))"

help-all: ## Show every target, including single builds for CI
	@node tools/make-help.mjs "$(firstword $(MAKEFILE_LIST))" --all

##@ CPU core and examples
.PHONY: build core portable example lights lod weather moving-contact lab-test
build: core ## Alias for make core

core: ## Build and test the C++23 CPU render core without a GPU
	$(call build,core,.,-DBUILD_TESTING=ON $(core_options))
	$(call ctest,core)

portable: ## Build and test the CPU core and the optional modules, such as sound and physics, without a GPU
	$(call build,portable,.,-DBUILD_TESTING=ON -DRAYSYNAPSE_BUILD_SHAPING=ON -DRAYSYNAPSE_BUILD_SOUND=ON -DRAYSYNAPSE_BUILD_INPUT=ON -DRAYSYNAPSE_BUILD_SAVE=ON -DRAYSYNAPSE_BUILD_NAVIGATION=ON -DRAYSYNAPSE_BUILD_PHYSICS=ON -DRAYSYNAPSE_BUILD_ASSETS=ON -DRAYSYNAPSE_BUILD_ANIMATION=ON -DRAYSYNAPSE_BUILD_MATERIALS=ON -DRAYSYNAPSE_MATERIAL_JSON=ON)
	$(call ctest,portable)

example: ## Prepare a triangle and Pocket Cosmos on the CPU
	$(call build,first-frame,examples/first-frame)
	node -e "const fs = require('node:fs'), cp = require('node:child_process'), p = require('node:path'), d = process.argv[1], exe = ['first-frame', 'first-frame.exe', p.join('Release', 'first-frame.exe')].map((n) => p.join(d, n)).find((f) => fs.existsSync(f)); if (!exe) process.exit(1); cp.execFileSync(exe, { stdio: 'inherit' })" "$(BUILD)/first-frame"
	$(call ctest,first-frame,-V)

lights: ## Compare tiled, clustered and overflow light IDs without a GPU
	$(call build,light-selection,examples/light-selection)
	$(call ctest,light-selection,-V)

lod: ## Build the CPU level of detail example and run its test
	$(call build,lod,examples/lod)
	$(call ctest,lod)

weather: ## Build the CPU weather example and run its test
	$(call build,weather,examples/weather)
	$(call ctest,weather)

moving-contact: ## Sweep a particle against a two-joint skinned triangle
	$(call build,moving-contact,examples/moving-contact)
	$(call ctest,moving-contact)

lab-test: ## Run the native particle replay without a GPU
	$(call build,lab-test,examples/particle-lab)
	$(call ctest,lab-test)

##@ Windows players. make start builds and opens them
.PHONY: game crossing orbit district sound-walk physics-yard toy-town first-words hills fires coal relay viewer viewer-capture station relay-models
game: station ## Pack Night Line and build the native game into BUILD/game/player
	$(call build,game,examples/game,"-DSTATION_PACK:FILEPATH=$(station_pack)")
	$(call ctest,game)

crossing: ## Build Signal Crossing for Windows with GPU skinning and a live camera
	$(call build,stage-check,examples/stage-check,-DSTAGE_CHECK_GAME=ON)

orbit: ## Build Tidal Relay for D3D12 and test its spawn and collision rules
	$(call build,orbit,examples/orbit)
	$(call ctest,orbit)

district: ## Build the District level for D3D12: streamed blocks, a GPU-posed crowd and a live screen
	$(call build,district,examples/district)
first-words: ## Build First Words for D3D12: a woman walks up and speaks to you
	$(call build,first-words,examples/first-words)
sound-walk: ## Build Sound Walk for D3D12: a yard that uses the whole sound module
	$(call build,sound-walk,examples/sound-walk)
physics-yard: ## Build Physics Yard for D3D12: a yard that uses the whole physics module
	$(call build,physics-yard,examples/physics-yard)
toy-town: ## Build Toy Town for D3D12: two hundred people who find their way
	$(call build,toy-town,examples/toy-town)
hills: ## Build Hills for D3D12: the robot on heightfield terrain with a painted path
	$(call build,hills,examples/hills)

fires: ## Build Fires for D3D12: live fire and smoke on the stock pipeline
	$(call build,fires,examples/fires)

coal: ## Build the Windows fire example and test its CPU contracts
	$(call build,coal-native,examples/last-coal)
	$(call ctest,coal-native)

relay: relay-models ## Build Relay for Windows D3D12 and compare animation with the authored poses
	$(call build,relay,examples/relay,-DRELAY_MODELS:PATH="$(abspath $(BUILD))/relay-models")
	$(call ctest,relay)

viewer: ## Build the Windows D3D12 model viewer into out/viewer/player
	$(call build,viewer,examples/model-viewer)

viewer-capture: OUTPUT ?= $(BUILD)/viewer-capture.png
viewer-capture: ## Save a PNG from the built Windows viewer with OUTPUT and QUALITY
	node -e "const fs = require('node:fs'), cp = require('node:child_process'), p = require('node:path'), out = p.resolve(process.argv[2]); fs.mkdirSync(p.dirname(out), { recursive: true }); cp.execFileSync(p.resolve(process.argv[1]), ['--capture', out, '--quality', process.argv[3]], { stdio: 'inherit' })" "$(BUILD)/viewer/player/model-viewer.exe" "$(OUTPUT)" "$(QUALITY)"

station: ## Export the Night Line station with Blender, or reuse it
	node examples/night-line/build.mjs --out "$(BUILD)/night-line"

relay-models: ## Generate Relay's editable Blender keys and compile both rigs
	node examples/relay/build.mjs "$(BUILD)/relay-models"

##@ Browser players. Activate Emscripten first, or use make start
.PHONY: game-web crossing-web orbit-web district-web sound-walk-web physics-yard-web toy-town-web first-words-web hills-web fires-web coal-web relay-web viewer-web starter-web particle-lab-web kit-check-web site
game-web: station ## Pack Night Line and build the WebGPU game into BUILD/game-web/player
	$(call build,game-web,examples/game,"-DSTATION_PACK:FILEPATH=$(station_pack)",emcmake)

crossing-web: ## Build Signal Crossing for WebGPU
	$(call build,stage-web,examples/stage-check,-DSTAGE_CHECK_GAME=ON,emcmake)

orbit-web: ## Build Tidal Relay for WebGPU
	$(call build,orbit-web,examples/orbit,,emcmake)

district-web: ## Build the District level for WebGPU
	$(call build,district-web,examples/district,,emcmake)
first-words-web: ## Build First Words for WebGPU
	$(call build,first-words-web,examples/first-words,,emcmake)
sound-walk-web: ## Build Sound Walk for WebGPU
	$(call build,sound-walk-web,examples/sound-walk,,emcmake)
physics-yard-web: ## Build Physics Yard for WebGPU
	$(call build,physics-yard-web,examples/physics-yard,,emcmake)
toy-town-web: ## Build Toy Town for WebGPU
	$(call build,toy-town-web,examples/toy-town,,emcmake)
hills-web: ## Build Hills for WebGPU
	$(call build,hills-web,examples/hills,,emcmake)

fires-web: ## Build Fires for WebGPU
	$(call build,fires-web,examples/fires,,emcmake)

coal-web: ## Build the WebGPU fire example with Emscripten and Slang
	$(call build,coal-web,examples/last-coal,,emcmake)

relay-web: relay-models ## Build Relay for Chromium WebGPU
	$(call build,relay-web,examples/relay,-DRELAY_MODELS:PATH="$(abspath $(BUILD))/relay-models",emcmake)

viewer-web: ## Build the Emscripten WebGPU model viewer into out/viewer-web/player
	$(call build,viewer-web,examples/model-viewer,,emcmake)

starter-web: ## Build the unchanged starter template for WebGPU, as the site hosts it
	$(call build,starter-web,examples/starter/template,"-DRAYSYNAPSE_ROOT:PATH=$(abspath .)",emcmake)

npm: ## Build the TypeScript package for npm as out/npm/raysynapse-<version>-npm.tgz
	$(call build,npm/native,packages/raysynapse/native,,emcmake)
	node packages/raysynapse/build.mjs --native "$(BUILD)/npm/native" --out "$(BUILD)/npm"

typescript-web: npm ## Build the TypeScript example with that package
	node examples/typescript/build.mjs --package "$(BUILD)/npm/package" --out "$(BUILD)/typescript/player"

particle-lab-web: ## Build the particle editor with Emscripten and Slang
	$(call build,particle-lab,examples/particle-lab,,emcmake)

kit-check-web: ## Build the renderer's checks for WebGPU. ./dev lamps opens the times of lamp shadows
	$(call build,kit-check-web,examples/kit-check,,emcmake)

.PHONY: games
games: coal-web particle-lab-web game-web orbit-web viewer-web starter-web district-web sound-walk-web physics-yard-web toy-town-web first-words-web ## Build the WebGPU games, Studio and flights that raysynapse.com hosts, into out/games
	$(call build,worlds-web,examples/worlds,,emcmake)
	node packaging/games.mjs
	node --test packaging/games.test.mjs

##@ Shortcuts for ./dev. They always use out/
.PHONY: night-line night-line-web particle-lab serve clean
night-line: ## Build the Blender railway hall and open it on Windows
	@$(dev) night-line --native

night-line-web: ## Build Night Line for WebGPU and serve it
	@$(dev) night-line $(web_port)

particle-lab: ## Build the particle editor and serve it
	@$(dev) particles $(web_port)

serve: ## Serve the WebGPU model viewer. game-serve, orbit-serve, coal-serve and relay-serve work the same way
	@$(dev) viewer $(web_port)

%-serve:
	@$(dev) $* $(web_port)

clean: ## Clean one CMake build under BUILD with CONFIG=core, portable, lod, weather, viewer or game
	cmake --build "$(BUILD)/$(CONFIG)" --target clean
