# Third-party notices

`framework/` contains patches to, and files written for, PSXRecomp revision
`854a658372b304c222a0d0cbbae16c66264b785e`. PSXRecomp is copyright Matthew
Stan and is provided under the PolyForm Noncommercial License 1.0.0. The
upstream license is reproduced in
[`PSXRecomp-LICENSE.txt`](PSXRecomp-LICENSE.txt).

The build downloads the pinned upstream framework and its dependencies. Their
own notices remain in that checkout and resulting local build. No third-party
binaries are stored in this repository.

The optional in-game settings menu builds against Dear ImGui
1.93.0, copyright Omar Cornut and Dear ImGui contributors, under the MIT
License. The source archive is integrity-pinned in `CMakeLists.txt`; its license
is reproduced in [`Dear-ImGui-LICENSE.txt`](Dear-ImGui-LICENSE.txt).

The Windows launcher built with MSVC links the C library of Velopack 1.2.161,
copyright Caelan Sayler and Velopack Ltd., under the MIT License. The archive is
integrity-pinned in `src/launcher/CMakeLists.txt`; its license is reproduced in
[`Velopack-LICENSE.txt`](Velopack-LICENSE.txt).

The Windows launcher draws its text with FreeType 2.15.0, under the FreeType
License. Portions of this software are copyright © 2026 The FreeType Project
(https://freetype.org). All rights reserved. The archive is integrity-pinned in
`src/launcher/CMakeLists.txt`. Its license is reproduced in
[`FreeType-LICENSE.txt`](FreeType-LICENSE.txt).

The launcher carries cut-down copies of the Inter typeface 4.1, copyright The
Inter Project Authors, under the SIL Open Font License 1.1, and of 30 Lucide
icons 1.49.0, copyright Lucide Icons and Contributors, under the ISC License.
They are in `src/launcher/assets/`; their licenses are reproduced in
[`Inter-LICENSE.txt`](Inter-LICENSE.txt) and
[`Lucide-LICENSE.txt`](Lucide-LICENSE.txt).
The in-game Save states title also uses raster glyphs made from Inter ExtraBold.

The enhanced Earth in mission 10 uses NASA Earth Observatory's Blue Marble Next Generation surface imagery and the Blue Marble (2002) ocean-colour and cloud composites. Credit: NASA Goddard Space Flight Center, Reto Stöckli and Robert Simmon. The source links and packing recipe are in `src/game/render/assets/README.md`. Use follows NASA's [media usage guidelines](https://www.nasa.gov/nasa-brand-center/images-and-media/). NASA does not endorse this project.
