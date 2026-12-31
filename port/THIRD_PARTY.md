# Third-party code and licensing

The display layer in this folder starts from **NFSCVita**, which itself keeps code from **UG1VITA** (NDRWhun,
github.com/NDRWhun/UG1VITA). Both are under the MIT License ([LICENSE](LICENSE)). It was changed for this port: the
pictures in between, the shaders, the way draws are recorded. The parts below come from other projects and keep their
own terms.

## NFSUG2_VITA

`src/platform/shadercomp.cpp`, `include/platform/shadercomp.h` (the on-Vita Cg compile mode, not used by this port) and
`src/platform/sampler.cpp`, `include/platform/sampler.h` (sampling profiler), from NFSUG2_VITA by danos-x5
(github.com/danos-x5/NFSUG2_VITA), MIT License.

## IRIS Engine

`../vita` is IRIS Engine (irisEng) 0.2.3 by ka87 (github.com/ka87/irisEng), GNU General Public License version 3
([LICENSE](../LICENSE)), changed for the PS Vita. The libraries it carries are in `../vita/thirdparty`, each with its
own license.

## In the VPK, not in this repository

- FFmpeg (ffmpeg.org), GNU Lesser General Public License 2.1, built with the Bink decoder alone by
  `../vita/vita/video/ffmpeg.sh`.
- SDL3 (zlib License), FreeType (FreeType License), libpng and zlib, from VitaSDK.

## Beyond Good & Evil

The game's code, data and pictures belong to Ubisoft and are not part of this repository. You supply your own copy.
