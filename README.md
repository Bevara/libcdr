# libcdr
This filter draws the first page of CorelDRAW documents (CDR, CDT) and exchange files (CMX) using libcdr: shapes, texts with substitute fonts, pictures, pattern and fountain fills.

The formats: CorelDRAW 1 to 2 (WL), 3 to X3 (RIFF) and X4 and later (ZIP), CMX with 16- or 32-bit coordinates (but not its compressed form, CCX). The picture is the first page on white, at 150 dpi, its longer side kept between 900 and 4096 pixels.

What differs from CorelDRAW:
- texts are drawn with the module's own fonts (a sans serif, a serif and a fixed-width one, for the Latin, Greek and Cyrillic scripts), whatever the document asks for;
- the texts of CMX files, lenses other than plain transparency, PostScript fills, and objects other than rectangles, ellipses, polygons, curves, texts, pictures and embedded (OLE) objects are not drawn;
- colours are converted with fixed profiles, not those of the document.

libcdr comes with a patch (`libcdr.patch`, beside it) that adds the texts, the arrowheads and the nested groups of CorelDRAW 1 and 2 files.

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute libcdr_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
