# OP-Z Companion: one-word commands. See README.md.
# .toolchain/ is per checkout (gitignored): fall back to the one in another worktree of this repo.
TOOLCHAIN     ?= $(firstword $(wildcard $(CURDIR)/.toolchain $(addsuffix /.toolchain,$(shell git worktree list --porcelain 2>/dev/null | sed -n 's/^worktree //p'))))
IDF_PATH_LOCAL = $(TOOLCHAIN)/esp-idf
IDF_TOOLS      = $(TOOLCHAIN)/tools
GENERATOR      = $(if $(shell command -v ninja),-G Ninja,)
PORT          ?= $(shell ls /dev/cu.usbmodem* 2>/dev/null | head -1)
SIZE          ?= 536x240
IDF_ENV        = test -d "$(IDF_PATH_LOCAL)" || { echo "No ESP-IDF toolchain: run make bootstrap"; exit 1; } && export IDF_TOOLS_PATH=$(IDF_TOOLS) && . $(IDF_PATH_LOCAL)/export.sh >/dev/null &&

.PHONY: bootstrap build-desktop run-simulator test test-asan capture-screenshots build-firmware flash-firmware monitor clean references

bootstrap:            ## host tools, pinned ESP-IDF, upstream references
	tools/bootstrap.sh

references:           ## clone upstream references at the pinned commits
	tools/fetch-references.sh

build-desktop:
	cmake -S . -B build $(GENERATOR) -DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build build

run-simulator: build-desktop
	./build/platform/desktop/opz_sim --size $(SIZE)

test: build-desktop
	ctest --test-dir build --output-on-failure

test-asan:
	cmake -S . -B build-asan $(GENERATOR) -DCMAKE_BUILD_TYPE=RelWithDebInfo -DOPZ_SANITIZE=ON -DOPZ_BUILD_SDL=OFF
	cmake --build build-asan
	ctest --test-dir build-asan --output-on-failure

capture-screenshots: build-desktop
	mkdir -p out/screenshots
	./build/platform/desktop/opz_shots out/screenshots/fixtures
	./build/platform/desktop/opz_tour out/screenshots/virtual-opz

build-firmware:
	$(IDF_ENV) cd firmware && idf.py -DIDF_TARGET=esp32s3 build && idf.py merge-bin -o opz_companion_merged.bin
	@echo "Artifacts: firmware/build/opz_companion.bin firmware/build/opz_companion_merged.bin"

flash-firmware:
	@test -n "$(PORT)" || (echo "No serial port found: make flash-firmware PORT=/dev/cu.usbmodemXXXX" && exit 1)
	$(IDF_ENV) cd firmware && idf.py -p $(PORT) flash

monitor:
	$(IDF_ENV) cd firmware && idf.py -p $(PORT) monitor

clean:
	rm -rf build build-asan firmware/build firmware/build-c6 out

C6_REPLAY ?= OFF
C6_IDF = $(IDF_ENV) cd firmware && idf.py -B build-c6 -DOPZ_C6_REPLAY=$(C6_REPLAY) -DIDF_TARGET=esp32c6 -DSDKCONFIG=$(CURDIR)/firmware/sdkconfig.c6
.PHONY: build-c6 flash-c6 monitor-c6 menuconfig-c6
build-c6:
	$(C6_IDF) build merge-bin -o opz_companion_merged.bin
menuconfig-c6:
	$(C6_IDF) menuconfig
flash-c6 monitor-c6:
	@test -n "$(PORT)" || (echo "Specify PORT=/dev/cu.usbmodemXXXX" && exit 1)
	$(C6_IDF) -p $(PORT) $(subst -c6,,$@)

# M5Stack Cardputer ADV (ESP32-S3, no PSRAM). Own build dir and sdkconfig, like the C6.
CARDPUTER_IDF = $(IDF_ENV) cd firmware && IDF_COMPONENT_MANAGER=0 idf.py -B build-cardputer -DOPZ_CARDPUTER=ON -DIDF_TARGET=esp32s3 -DSDKCONFIG=$(CURDIR)/firmware/sdkconfig.cardputer
.PHONY: build-cardputer flash-cardputer monitor-cardputer menuconfig-cardputer
build-cardputer:
	$(CARDPUTER_IDF) build merge-bin -o opz_companion_merged.bin
	python3 tools/make_cardputer_bin.py firmware/build-cardputer/opz_companion_merged.bin firmware/build-cardputer/opz-companion-cardputer-adv.bin
	cp firmware/build-cardputer/opz_companion.bin firmware/build-cardputer/opz-companion-cardputer-adv-update.bin
	@echo "Artifacts: firmware/build-cardputer/opz-companion-cardputer-adv.bin (esptool at 0x0, or M5Launcher)"
	@echo "           firmware/build-cardputer/opz-companion-cardputer-adv-update.bin (esptool at 0x20000, keeps pairing)"
menuconfig-cardputer:
	$(CARDPUTER_IDF) menuconfig
flash-cardputer monitor-cardputer:
	@test -n "$(PORT)" || (echo "Specify PORT=/dev/cu.usbmodemXXXX" && exit 1)
	$(CARDPUTER_IDF) -p $(PORT) $(subst -cardputer,,$@)
