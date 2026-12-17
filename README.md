<!--
SPDX-FileCopyrightText: 2020 Carl Schwan <carl@carlschwan.eu>

SPDX-License-Identifier: BSD-2-Clause
-->

# Kollage

## Introduction

Kollage is a set of QtQuick components providing basic image editing
capabilities.

![Video in action](koko-animation.mp4)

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
