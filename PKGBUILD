# Maintainer: Alexandra Shayna Kömmerling
#
# Packages the working tree as it stands, not a released tarball: this fork is developed
# and installed locally, so the version is derived from the committed git state.

pkgname=kollage-local
pkgver=0.6.2.r189.g728c7a1bb1f3
pkgrel=1
pkgdesc='Kollage Qt Quick image annotation library (local committed fork)'
arch=('x86_64')
url='https://github.com/PsychedelicShayna/kollage'
license=('LGPL-2.1-or-later')
# kirigami: the installed org.kollage QML module imports org.kde.kirigami at runtime.
depends=('gcc-libs' 'glibc' 'highway' 'kconfig' 'kirigami' 'qt6-base' 'qt6-declarative')
makedepends=('cmake' 'ninja' 'extra-cmake-modules' 'git')
# Deliberately coinstallable with the system kquickimageeditor: this fork renames the
# library, target and QML module so both can live on the same machine.
options=('!strip')
source=()
_source_root=${KOLLAGE_SOURCE_DIR:-$startdir}

pkgver() {
    cd "$_source_root"
    # The declared project version is authoritative; a bare tag can lag behind it and would
    # make a newer build look like a downgrade to pacman.
    local base
    base=$(sed -n 's/^project(Kollage .*VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt | head -n1)
    printf '%s.r%s.g%s' "${base:-0.6.2}" "$(git rev-list --count HEAD)" "$(git rev-parse --short=12 HEAD)"
}

build() {
    cmake -S "$_source_root" -B "$srcdir/build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/usr \
        -DBUILD_TESTING=ON
    cmake --build "$srcdir/build"
}

check() {
    ctest --test-dir "$srcdir/build" --output-on-failure
}

package() {
    DESTDIR="$pkgdir" cmake --install "$srcdir/build"
}
