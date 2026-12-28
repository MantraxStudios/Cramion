# Componentes de terceros / Third-party notices

Cramion usa estas librerías, cada una con su propia licencia. Los juegos exportados incluyen las que usa el Runtime; sus avisos de copyright deben acompañar al juego (basta con copiar este archivo y la carpeta `licencias/` del paquete junto al ejecutable).

Cramion uses the following libraries, each under its own license. Exported games include the ones the Runtime uses; keep their copyright notices with your game (copying this file and the package's `licencias/` folder next to the executable is enough).

| Componente | Licencia | Origen |
|---|---|---|
| Dear ImGui (docking) | MIT | https://github.com/ocornut/imgui |
| ImGuizmo | MIT | https://github.com/CedricGuillemet/ImGuizmo |
| EnTT | MIT | https://github.com/skypjack/entt |
| Jolt Physics | MIT | https://github.com/jrouwe/JoltPhysics |
| miniaudio 0.11.26 (audio; versión fijada en `CramionCore/CMakeLists.txt`) | Dominio público (Unlicense) o MIT-0 | https://github.com/mackron/miniaudio |
| ENet | MIT | https://github.com/lsalzman/enet |
| Recast & Detour | zlib | https://github.com/recastnavigation/recastnavigation |
| meshoptimizer | MIT | https://github.com/zeux/meshoptimizer |
| bc7enc (compresión de texturas BC7, `CramionFX/vendor/bc7enc`) | MIT o dominio público (Unlicense) | https://github.com/richgel999/bc7enc_rdo |
| Vulkan Memory Allocator 3.3.0 (asignador de memoria de la GPU, `CramionFX/vendor/vma`) | MIT | https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator |
| astc-encoder 5.3.0 (compresión de texturas ASTC para Android al exportar, solo el editor; versión fijada con su SHA-256) | Apache-2.0 | https://github.com/ARM-software/astc-encoder |
| xatlas (UV de lightmap automáticas, solo el editor; `CramionCore/vendor/xatlas`, commit f700c7790aaa030e794b52ba7791a05c085faf0c) | MIT | https://github.com/jpcy/xatlas |
| zstd | BSD-3-Clause | https://github.com/facebook/zstd |
| nlohmann/json | MIT | https://github.com/nlohmann/json |
| assimp | BSD-3-Clause | https://github.com/assimp/assimp |
| ufbx 0.23.1 (cargador de FBX, `CramionFX/vendor/ufbx`, commit 26a482ae66871d7de36eb722aa060bce95bce274) | MIT o dominio público (Unlicense) | https://github.com/ufbx/ufbx |
| stb (commit 4e9b368bfc071e97206ea5c6adba68dd0cbf8897) | Dominio público o MIT | https://github.com/nothings/stb |
| OpenXR SDK (loader) | Apache-2.0 | https://github.com/KhronosGroup/OpenXR-SDK |
| Vulkan SDK / headers | Apache-2.0 | https://vulkan.lunarg.com |
| glslang | BSD-3-Clause y otras (ver su repositorio) | https://github.com/KhronosGroup/glslang |
| shaderc (`shaderc_shared.dll` del Vulkan SDK, compila los `.crshader` en tiempo de ejecución; va con el editor, el paquete y los juegos exportados) | Apache-2.0 | https://github.com/google/shaderc |
| SPIRV-Tools (dentro de `shaderc_shared.dll`: validación y optimización de SPIR-V) | Apache-2.0 | https://github.com/KhronosGroup/SPIRV-Tools |
| DirectX Shader Compiler | LLVM (Apache-2.0 con excepción LLVM) / NCSA | https://github.com/microsoft/DirectXShaderCompiler |
| AMD FidelityFX (FSR 3.1, SDK 1.1.4) | MIT | https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK |
| AMD FidelityFX FSR 1 (cabeceras de shader `ffx_a.h` y `ffx_fsr1.h`, commit a21ffb8f6c13233ba336352bdff293894c706575) | MIT | https://github.com/GPUOpen-Effects/FidelityFX-FSR |
| NVIDIA DLSS (Super Resolution y Ray Reconstruction) | NVIDIA RTX SDKs License (ver `licencias/NVIDIA-DLSS-LICENSE.txt`) | https://github.com/NVIDIA/DLSS |
| bundletool (solo exportación Android) | Apache-2.0 | https://github.com/google/bundletool |
| llvm-mingw (compilador de los scripts de C++ incluido con el editor, `toolchain/`; no va en los juegos exportados) | Apache-2.0 con excepción LLVM; las cabeceras y librerías de mingw-w64 con las suyas (ver `licencias/llvm-mingw-LICENSE.txt`) | https://github.com/mstorsjo/llvm-mingw |
| WebXR Input Profiles (modelos de los mandos de Meta Quest 3) | MIT | https://github.com/immersive-web/webxr-input-profiles |
| XeGTAO (algoritmo de la oclusión ambiental GTAO con normales dobladas, adaptado en `CramionFX/shaders/gtao.frag`) | MIT | https://github.com/GameTechDev/XeGTAO |
| Monocypher 4.0.2 (firma Ed25519 de las releases: `crypto_ed25519_*` en el actualizador, el editor y `crfirma`; versión fijada con su SHA-256; no va en los juegos exportados) | CC0-1.0 o BSD-2-Clause (a elegir) | https://github.com/LoupVaillant/Monocypher |
| Fotos del suelo de ambientCG y Poly Haven (biblioteca del generador de terreno, carpeta `suelos/`; el juego exportado lleva solo las que usa) | CC0-1.0 | https://ambientcg.com y https://polyhaven.com |

SPIRV-Cross no se enlaza: en `CramionFX/vendor/include` solo hay cabeceras del Vulkan SDK que el motor no incluye.

SPIRV-Cross is not linked: `CramionFX/vendor/include` only holds Vulkan SDK headers the engine does not include.

miniaudio va en la versión 0.11.26 (etiqueta `0.11.26`, commit `877ea4a7c2601c7b0f2a44e83dfac42e6470fea6`) sin cambios. Se subió desde la 0.11.25 porque esa tenía un uso de memoria ya liberada en el gestor de recursos cuando falla la carga de un archivo de sonido (`ma_resource_manager_data_buffer_node_acquire`), que encontró ASan en las pruebas rápidas; la 0.11.26 lo corrige ("Resource Manager: Fixed a possible crash when loading fails").

miniaudio is pinned to 0.11.26 (tag `0.11.26`, commit `877ea4a7c2601c7b0f2a44e83dfac42e6470fea6`), unmodified. It was upgraded from 0.11.25, which had a use-after-free in the resource manager when a sound file fails to load (`ma_resource_manager_data_buffer_node_acquire`), found by ASan in the fast tests; 0.11.26 fixes it ("Resource Manager: Fixed a possible crash when loading fails").

Estas licencias se aplican solo a esos componentes. El resto de Cramion se rige por [LICENSE](LICENSE).

These licenses apply only to those components. The rest of Cramion is governed by [LICENSE](LICENSE).

## Fotos del suelo (ambientCG y Poly Haven)

Las 28 fotos de la biblioteca de suelos (`suelos/`, junto al editor) son de dominio público: Creative Commons CC0 1.0 (https://creativecommons.org/publicdomain/zero/1.0/). No hace falta citarlas en tu juego. `suelos/FUENTES.txt` dice de dónde sale cada una, quién la hizo y qué se le ha cambiado (tamaño, tono, claridad y mapas juntos en un archivo).

The 28 photos of the ground library (`suelos/`, next to the editor) are in the public domain under Creative Commons CC0 1.0. No attribution is needed in your game. `suelos/FUENTES.txt` lists the source and author of each one and what was changed (size, tone, brightness and maps packed into one file).

## Plantillas del editor (modelos, animaciones, texturas y sonidos)

Van en `plantillas/`, junto al editor, y en los proyectos que se crean con ellas. Cada proyecto lleva sus créditos en `Assets/Creditos.txt` (el del coche, en `Assets/CREDITOS.txt`): consérvalo si publicas un juego con estos recursos (lo piden MIT, CC BY y OFL).

They ship in `plantillas/`, next to the editor, and in the projects created from them. Each project carries its credits in `Assets/Creditos.txt` (`Assets/CREDITOS.txt` in the car template): keep it if you publish a game that uses these assets (MIT, CC BY and OFL require it).

| Recurso | Origen | Licencia |
|---|---|---|
| Soldados; andar, trotar y correr | Microsoft Rocketbox (https://github.com/microsoft/Microsoft-Rocketbox) | MIT |
| Andar de lado y hacia atrás | The 100STYLE Dataset, Ian Mason (https://www.ianxmason.com/100style/) | CC BY 4.0 |
| Salto y voltereta | Universal Animation Library, Quaternius (https://quaternius.com) | CC0-1.0 |
| Manos y brazos en primera persona | Human Base Meshes, Blender Studio (https://www.blender.org) | CC0-1.0 |
| Objetos, pistola, rocas y texturas | Poly Haven (https://polyhaven.com) | CC0-1.0 |
| Disparos | The Free Firearm Sound Library | CC0-1.0 |
| Pasos, recargas, golpes y ambiente | OpenGameArt (https://opengameart.org; autores en `Creditos.txt`) | CC0-1.0 |
| Coche de la plantilla *Coche hiperrealista* (modificado) | "Rear-Engine Sports Coupe" by vinish.dev (https://vinish.dev/free-3d-models/) | CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/) |
| Letra de la interfaz | Barlow, Barlow Condensed y Michroma | OFL-1.1 |

## WebXR Input Profiles

La malla de los mandos de Meta Quest 3 (Touch Plus) integrada en el motor sale de `@webxr-input-profiles/assets` 1.0. La licencia no da permiso para usar las marcas de los fabricantes (Meta, Quest).

The built-in Meta Quest 3 (Touch Plus) controller mesh comes from `@webxr-input-profiles/assets` 1.0. The license does not grant permission to use the manufacturers' trademarks (Meta, Quest).

```
MIT License

Copyright (c) 2019 Amazon

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is furnished
to do so, subject to the following conditions:

The above copyright notice and this permission notice (including the next
paragraph) shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS
OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## Vulkan Memory Allocator

Asigna la memoria de la GPU (buffers y texturas) y lleva el anillo de staging. Va en el editor y en los juegos exportados (lo usa el Runtime).

Allocates GPU memory (buffers and textures) and runs the staging ring. It ships with the editor and with exported games (the Runtime uses it).

```
Copyright (c) 2017-2025 Advanced Micro Devices, Inc. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## astc-encoder

Comprime a ASTC 4x4 las texturas de los juegos exportados a Android (opción "Texturas de móvil"). Solo va en el editor: el juego exportado lleva las texturas ya comprimidas, no el compresor. Se descarga en la versión 5.3.0 (SHA-256 fijado en `CramionFX/CMakeLists.txt`) y se compila sin cambios.

Compresses the textures of games exported to Android to ASTC 4x4 ("Mobile textures" option). It only ships with the editor: exported games carry the already compressed textures, not the compressor. Version 5.3.0 is downloaded (SHA-256 pinned in `CramionFX/CMakeLists.txt`) and built unmodified.

```
Copyright 2011-2025 Arm Limited

Licensed under the Apache License, Version 2.0 (the "License"); you may not
use this file except in compliance with the License. You may obtain a copy
of the License at:

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
License for the specific language governing permissions and limitations
under the License.
```

## xatlas

Genera las UV de lightmap (UV2) en el editor al hornear la iluminación. No va en los juegos exportados (el Runtime no lo usa).

Generates the lightmap UVs (UV2) in the editor when baking lighting. It is not shipped with exported games (the Runtime does not use it).

```
MIT License

Copyright (c) 2018-2020 Jonathan Young

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## XeGTAO

La oclusión ambiental GTAO (`CramionFX/shaders/gtao.frag`: horizontes por cortes, integral del coseno y normales dobladas) sigue el código de XeGTAO, reescrito en GLSL para el renderizador de Cramion.

The GTAO ambient occlusion (`CramionFX/shaders/gtao.frag`: per-slice horizons, cosine-weighted integral and bent normals) follows the XeGTAO code, rewritten in GLSL for the Cramion renderer.

```
MIT License

Copyright (C) 2016-2021, Intel Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Monocypher

Comprueba la firma Ed25519 (RFC 8032) de los paquetes de las actualizaciones (`CramionUpdater/src/Signature.cpp`) y firma las releases con `crfirma`. Se descarga en la versión 4.0.2 (SHA-256 fijado en `CramionUpdater/CMakeLists.txt`) y se compilan sin cambios `src/monocypher.c` y `src/optional/monocypher-ed25519.c`. Va en el editor y el actualizador; no en los juegos exportados. Se usa con la licencia BSD-2-Clause (también se ofrece como CC0-1.0).

Verifies the Ed25519 (RFC 8032) signature of update packages (`CramionUpdater/src/Signature.cpp`) and signs releases with `crfirma`. Version 4.0.2 is downloaded (SHA-256 pinned in `CramionUpdater/CMakeLists.txt`) and `src/monocypher.c` and `src/optional/monocypher-ed25519.c` are built unmodified. It ships with the editor and the updater, not with exported games. Used under the BSD-2-Clause license (it is also offered as CC0-1.0).

```
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
