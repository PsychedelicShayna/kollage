# Thin wrapper around CMake and makepkg so the local package can be built and installed
# with one command. CMake still owns the actual build; this only sequences it.
#
#   make            build into build/
#   make test       build, then run the test suite
#   make package    produce dist/*.pkg.tar.zst
#   sudo make install   package (as the invoking user) then pacman -U the result
#   make clean      remove build/, dist/ and makepkg leftovers

BUILD_DIR ?= build
DIST_DIR  ?= dist
# makepkg refuses to run as root, so under sudo we hand that step back to the real user.
BUILD_USER := $(if $(SUDO_USER),$(SUDO_USER),$(shell id -un))
PACMAN     := $(if $(filter 0,$(shell id -u)),pacman,sudo pacman)

.PHONY: all build test package install clean

all: build

build:
	cmake -S . -B $(BUILD_DIR) -G Ninja \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX=/usr \
		-DBUILD_TESTING=ON
	cmake --build $(BUILD_DIR)

test: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

package:
	mkdir -p $(DIST_DIR) $(BUILD_DIR)/makepkg
	@if [ "$$(id -u)" = 0 ]; then \
		echo "makepkg cannot run as root; building as $(BUILD_USER)"; \
		sudo -u $(BUILD_USER) env PKGDEST="$(CURDIR)/$(DIST_DIR)" BUILDDIR="$(CURDIR)/$(BUILD_DIR)/makepkg" makepkg --force --noconfirm; \
	else \
		PKGDEST="$(CURDIR)/$(DIST_DIR)" BUILDDIR="$(CURDIR)/$(BUILD_DIR)/makepkg" makepkg --force --noconfirm; \
	fi

install: package
	@pkg=$$(ls -t $(DIST_DIR)/*.pkg.tar.zst 2>/dev/null | head -n1); \
	if [ -z "$$pkg" ]; then echo "no package built"; exit 1; fi; \
	echo "installing $$pkg"; \
	$(PACMAN) -U --noconfirm "$$pkg"

clean:
	rm -rf $(BUILD_DIR) $(DIST_DIR)
