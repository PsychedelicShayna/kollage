<!--
SPDX-FileCopyrightText: 2020 Carl Schwan <carl@carlschwan.eu>

SPDX-License-Identifier: BSD-2-Clause
-->

# Kollage

## Introduction

Kollage is a set of QtQuick components providing basic image editing
capabilities.

![Video in action](koko-animation.mp4)

## Joining annotations

Join Selected turns adjacent layers into one editable raster. It keeps the baked
alpha, so gaps stay transparent and moving or erasing the result reveals the
layers underneath. Shapes with shadows or multiple paint passes are drawn as
one layer on the unrotated pixel grid, so their edges round the same way before
and after joining. Where layers overlap on an opaque backdrop, Kollage also
compensates for rounding the joined raster once instead of each layer. It leaves
the baked pixel alone if the required colour cannot be represented at that
alpha or if the backdrop is translucent. In those cases edge pixels can differ.

## Building the library

On x86_64 Linux with Nix flakes enabled, run `nix build`. The default package
contains the library, its CMake configuration and the `org.kollage` QML module.
To build Spectacular against this checkout, use
`nix build --override-input kollage path:/absolute/path/to/kollage` in Spectacular.

On Arch Linux, install the dependencies listed in `PKGBUILD`, then run
`make package` as your regular user. It runs the tests and writes the package
to `dist/` without installing it. The version comes from Git; makepkg updates
only the copy of `PKGBUILD` in `build/makepkg/`.

## Examples

An example can be found in [the examples folder](examples).

## License

Kollage is licensed under the Lesser General Public License version
2.1 or later. A copy of the license can be found in
[this repo](LICENSES/LGPL-2.1-or-later.txt).

The examples are licensed under the 2-Clause BSD, that can be found in
[here](LICENSES/BSD-2-Clause.txt).
