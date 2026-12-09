BUILD_DIR ?= build
BUILD_TYPE ?= Release
PREFIX ?= /usr
SYSCONFDIR ?= /etc
CMAKE ?= cmake
CTEST ?= ctest

.PHONY: all build setup test install clean debug

all: build

build: setup
	$(CMAKE) --build "$(BUILD_DIR)"

setup:
	$(CMAKE) -S . -B "$(BUILD_DIR)" -G Ninja \
		-DCMAKE_BUILD_TYPE="$(BUILD_TYPE)" \
		-DCMAKE_INSTALL_PREFIX="$(PREFIX)" \
		-DCMAKE_INSTALL_SYSCONFDIR="$(SYSCONFDIR)"

test: build
	$(CTEST) --test-dir "$(BUILD_DIR)" --output-on-failure

install: build
	DESTDIR="$(DESTDIR)" $(CMAKE) --install "$(BUILD_DIR)"

clean:
	rm -rf "$(BUILD_DIR)"

debug:
	$(MAKE) BUILD_DIR=build-debug BUILD_TYPE=Debug build
