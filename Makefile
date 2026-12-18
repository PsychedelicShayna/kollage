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
# makepkg refuses to run as root, so under sudo we hand every packaging step back to the real user.
AS_USER := $(if $(and $(SUDO_USER),$(filter 0,$(shell id -u))),sudo -u "$(SUDO_USER)")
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

# makepkg rewrites pkgver in its recipe. Give it a disposable copy and keep
# the recipe, scratch files and output writable by the same user under sudo.
PKG_DIR := $(abspath $(BUILD_DIR)/makepkg)

package:
	$(AS_USER) mkdir -p "$(DIST_DIR)" "$(PKG_DIR)"
	$(AS_USER) cp PKGBUILD "$(PKG_DIR)/PKGBUILD"
	cd "$(PKG_DIR)" && $(AS_USER) env KOLLAGE_SOURCE_DIR="$(CURDIR)" \
		PKGDEST="$(abspath $(DIST_DIR))" BUILDDIR="$(PKG_DIR)" makepkg --force --noconfirm

install: package
	@pkg=$$(ls -t $(DIST_DIR)/*.pkg.tar.zst 2>/dev/null | head -n1); \
	if [ -z "$$pkg" ]; then echo "no package built"; exit 1; fi; \
	echo "installing $$pkg"; \
	$(PACMAN) -U --noconfirm "$$pkg"

clean:
	rm -rf $(BUILD_DIR) $(DIST_DIR)
