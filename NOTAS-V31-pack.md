# Tanda 3.1, bloque v31-pack: paquete sin descomprimir

Rama `v31-pack` (desde `main` = bb15735, 3.0.2). ROADMAP 3.5, P1: el juego exportado lee sus assets directamente del
`.crpack` en vez de descomprimirlo entero al primer arranque.

## Entrada para el CHANGELOG

### Añadido
- **Paquete sin descomprimir (modo directo)**. El juego exportado lee los assets del `.crpack` en su sitio: el primer
  arranque no espera a descomprimir y el disco no guarda el paquete dos veces. Cada archivo sale del paquete cuando se
  lee, verificado con su XXH64 (los grandes, por trozos, bloque a bloque con las sumas CRPX de la 3.0), desde varios
  hilos a la vez. En Android se lee dentro del APK (va sin comprimir en el zip) o del OBB. Con PuertoEsmeralda: el
  primer arranque llega a la escena ~5 s antes (13,4 s frente a 18,4-19,3 s) y el juego ocupa 1,45 GB menos.
- Capa de archivos virtual (`CramionFX/core/Vfs.h`): `vfs::ifstream`, `exists`, `file_size`, `directory_iterator`... que
  miran primero el paquete montado y después el disco. Todas las lecturas del runtime pasan por ella: escenas, prefabs,
  modelos (también los que lee assimp), texturas e imágenes (stb desde memoria), sonidos (miniaudio con un `ma_vfs` que
  lee del paquete, también la música por trozos), terrenos, mundos de bloques, navegación, horneados, scripts visuales,
  localización, DataPacks y mods.
- Lo que necesita un archivo de verdad (vídeos para FFmpeg/Media Foundation, un `.datapack` que viene dentro del juego) se
  saca a disco la primera vez que se usa, verificado, y se reutiliza mientras el paquete no cambie.
- CVar `pack.Mode` (`directo` por defecto / `extraer`), `pack_mode=` en `game.ini`, variable de entorno
  `CRAMION_PACK_MODE` y, en *Configuraciones de compilación*, **Leer el paquete** (*Directo* / *Extraer* / *Directo
  siempre*).
- `cramion_pack_tool <proyecto> <carpeta>`: exporta para Windows sin abrir el editor, con el mismo paquete que *Exportar
  juego* (el código de la exportación está ahora en `CramionEditor/src/ExportPack.cpp` y lo usan los dos).
- Al exportar con *Directo*, si algún script de C++ del proyecto parece leer por su cuenta la carpeta de datos del juego
  (`Games/<juego>`), que en ese modo no tiene los assets, el juego se exporta con *Extraer* (como hasta la 3.0) y el
  resumen lo dice; *Directo siempre* no mira los scripts (solo avisa).

### Cambiado
- Si el paquete no se puede abrir o montar, el juego vuelve solo al modo extraer (lo de la 3.0) y lo dice en el registro.
  Si una lectura falla (paquete dañado, error de disco) se apunta y el siguiente arranque descomprime ese paquete; con un
  paquete nuevo vuelve a probar el modo directo.
- Al pasar de un modo a otro, lo descomprimido antes se aparta y se borra en segundo plano.
- Los paquetes de antes de la 3.0 (sin sumas) se leen en su sitio con el checksum de zstd de cada archivo. Un juego ya
  exportado sigue con su reproductor de siempre; si se actualiza al de la 3.1, su carpeta descomprimida se aparta y se
  borra sola.
- La base de assets lee las cabeceras de los assets en varios hilos al abrir el proyecto o el juego (también en el
  editor).

## Archivos tocados

Nuevos:
- `CramionFX/include/CramionFX/core/Vfs.h`, `CramionFX/src/core/Vfs.cpp`: la capa virtual (montajes, funciones como
  `std::filesystem`, `vfs::ifstream`, iteradores que juntan paquete y disco, `readFile`, `localPath`, `equivalent`).
- `CramionCore/include/CramionCore/project/PackMount.h`, `CramionCore/src/project/PackMount.cpp`: `PackArchive` (el
  paquete abierto: índice, lecturas posicionales seguras entre hilos con OVERLAPPED en Windows y `pread` en el resto,
  archivo entero verificado, trozos verificados, sacar a disco), `PackMount` (el `vfs::Provider` del juego), aviso de
  fallo (`<carpeta>.crpack_fallback`) y `choosePackMode`.
- `CramionCore/src/project/PackInternal.h`: lo que comparten `Pack.cpp` y `PackMount.cpp` (rutas seguras, manifiesto).
- `CramionEditor/src/ExportPack.h/.cpp`: la parte de la exportación que arma el `.crpack` (lista de archivos, static
  batching, texturas BC, texturas de móvil, shaders de Android, vídeos), sacada de `EditorExport.cpp`, y
  `scriptsReadingGameFolder` (el aviso de los scripts que leen `Games/<juego>`).
- `CramionEditor/tools/PackTool.cpp`: `cramion_pack_tool`.

Modificados (compartidos, cambios mínimos y localizados):
- `CramionEditor/player/PlayerMain.cpp`: `open_direct` antes de descomprimir (abre, elige modo, monta y abre el proyecto
  montado; si algo falla, lo de siempre) y tres comprobaciones de carpeta por `vfs::` (TextureCache y horneado).
- `CramionCore/src/asset/AssetManager.cpp` (3 líneas), `CramionCore/src/ecs/RenderSync.cpp` y
  `CramionFX/src/vk/VulkanRenderer.cpp` (decals: `stbi_load_from_memory`): solo `std::` → `vfs::` y el include.
- `CramionEditor/CMakeLists.txt`: el objetivo `cramion_pack_tool`, al final.

Lecturas pasadas a `vfs::` (cambio mecánico: `std::ifstream` → `vfs::ifstream`, `exists`/`file_size`/`is_directory`/
iteradores → `vfs::`): ai (BehaviorTree, StateMachine), anim (MotionMatching), asset (AssetDatabase, AssetDependencies,
BakedLightingFile, CrData, LightmapUv, MaterialAsset, ModelMaterials, NavMeshFile, PathReferences, RenderTextureAsset,
ShaderGraph, SurfaceShader), audio (Audio con `ma_vfs`, AudioMixerSettings), cvar, ecs (AnimatorController, Blueprint,
ComponentPresets, PrefabNesting, RenderSyncAnim, RuntimeMesh, SceneLoading, SceneSerializer, Tags), gameplay
(Accessibility, Dialogue, Localization), input, lighting (LightmapperScene, ReflectionProbes), navigation, physics
(Fracture, PhysicsSettings), project (DataPack, Mods, Project, TouchInterface), replay, scripting (Scripting,
VisualScript, ModEntry y las API AiApi, DataPackApi, GameplayApi, SceneStreamingApi, TestApi, VisualScriptRuntime),
terrain (HeightmapImport, TerrainData, TerrainGenerator, TerrainGrid), twod, vfx, video (VideoFiles, MfEngineDecoder),
voxel (FarTerrain, TextureGen, TexturePacks, VoxelSystem), world (WorldPartition); CramionFX asset (ImageFile desde
memoria, MeshLod, MobileTextures, ModelCache, ModelLoader con un `Assimp::IOSystem` sobre vfs, ObjLoader,
TextureCompression, TextureStats, UfbxLoader) y vk (CubeLut, EnvironmentMap, VfxPass, VulkanRendererOutput,
VulkanShader); CramionEditor (ImGuiLayer: la fuente del juego; GraphicsConfig).

`CramionCore/src/asset/AssetDatabase.cpp`: además, `refresh` hace la lista de archivos y lee las cabeceras en hasta 8
hilos (los repetidos se resuelven en el orden del recorrido, como antes).

Editor: `EditorExport.cpp` usa `ExportPack` (sin cambio de comportamiento; solo añade el aviso al resumen),
`BuildConfig.h/.cpp` y `EditorBuildConfigs.cpp` (Leer el paquete, `pack_mode` al final del struct y del JSON).
Pruebas: `CramionEditor/tests/BuildConfigTests.cpp` (`pack_mode` y el aviso; `CramionBuildConfigTests` compila además
`ExportPack.cpp`, una línea en `CramionEditor/CMakeLists.txt`).

Sin pasar a `vfs::` a propósito (no son assets del juego o van fuera de su carpeta): guardados (SaveGame, SaveFile),
Mods y DataPacks del jugador (`<juego>/Mods`, `%LOCALAPPDATA%/Cramion/Mods`), diario de DataPacks, informes de cierre,
caché de vídeo, Profiler, Steam, `game.ini`/banner (en `Game/` junto al .exe), shaders del motor y caché de pipelines,
VulkanDevice/XrSystem/TemporalUpscalers (DLL y drivers), CrwPack (Store), Importer y FileWatcher (solo editor),
`collectDependencies` de DataPack (lo usa el editor para crear un `.datapack`) y CppScripts (la DLL de los scripts va
junto al .exe; además lo toca v31-cpp).

## CVars, game.ini, entorno y API

| Dónde | Nombre | Valores | Qué |
|---|---|---|---|
| CVar | `pack.Mode` | `directo` (por defecto), `extraer` | Leer el `.crpack` en su sitio o descomprimirlo como hasta la 3.0. Se lee del `ProjectSettings/CVars.json` del paquete. |
| game.ini | `pack_mode=` | `directo`, `extraer` | Lo escribe *Leer el paquete* (solo `extraer`: con *Extraer*, o con *Directo* si un script lee `Games/<juego>`). Manda sobre la CVar. |
| Entorno | `CRAMION_PACK_MODE` | `directo`, `extraer` | Para probar. Manda sobre game.ini. |
| Carpeta | `.crpack_direct` | id del paquete | La carpeta de datos está en modo directo. |
| Junto a la carpeta | `<carpeta>.crpack_fallback` | id del paquete | Ese paquete falló en directo: el siguiente arranque extrae. |
| Configuración de compilación | `pack_mode` (JSON) | 0 directo, 1 extraer, 2 directo siempre | *Leer el paquete* (`exportPackMode`, `ExportPack.h`). |

Precedencia: CVar por defecto → `CVars.json` del paquete → `game.ini` → `CRAMION_PACK_MODE` → aviso de fallo.

API C++ del motor (no de los scripts: Api.gen.h no cambia): `cramion::vfs::{mount, unmount, unmountAll, packed,
localPath, readFile, ifstream, exists, is_regular_file, is_directory, file_size, last_write_time, status, is_empty,
equivalent, directory_iterator, recursive_directory_iterator}`; `cramion::project::{PackArchive, PackMount, PackMode,
packModeFromText, packModeSetting, choosePackMode, packFallbackFile, packFallbackActive, writePackFallback}`;
`cramion::editor::{collectProjectPack, referencedImages, ExportPackJob, buildExportPack, scriptsReadingGameFolder,
ExportPackMode, exportPackMode}`; `lighting::LightmapUvSet::Source::bytes` (al final del struct).

## Medidas

PuertoEsmeralda (copia de `v31-tanda/PuertoEsmeralda`) exportado con `cramion_pack_tool` (el mismo código que
*Exportar juego*) en `v31-tanda/PuertoEsmeralda-export/` (cómo rehacerlo: `COMO-REHACER.txt` allí). Paquete: 3816
archivos, **115,8 MB** (1449,7 MB sin comprimir: 2027 modelos `.crdata` 790,9 MB, 1338 texturas `.dds` 617,4 MB, la
escena 32,5 MB). Exportar con la herramienta: 200 s.

Cada medida: el juego en el escritorio oculto (`oculto.ps1`, `--mute --instance 8`), el modo con `CRAMION_PACK_MODE`,
hasta *Ventana del juego en pantalla*. Tiempos de las marcas `[Arranque]` (segundos desde que arranca el proceso).
"Primero" = sin la carpeta `%LOCALAPPDATA%/Cramion/Games/PuertoEsmeralda_8`; "siguiente" = con lo que dejó el anterior.
Logs: `v31-tanda/informes/pack-*.txt`; tabla: `python -I v31-tanda/PuertoEsmeralda-export/tabla.py`.

Ojo con este PC: el juego exportado (con su `.crpack`) está en D:, un **disco duro** (HDD de 5400 rpm que comparten las
compilaciones de los tres bloques), y la carpeta de datos en C:, un SSD NVMe. En modo directo las lecturas van al
paquete del HDD (casi siempre ya en la caché del sistema: son 116 MB); en modo extraer, a la copia del SSD. Además,
durante todas las medidas otro proceso ajeno a las pruebas ocupaba ~9 de los 16 hilos de la CPU, y el recuento de
"procesos de compilación" de las tablas solo veía `clang`/`clang++`/`lld`/`ninja` (no el `clang-23` de v31-cpp): desde
la medida con el recorrido en paralelo, `medir.ps1` apunta los núcleos que usaron de verdad los compiladores.

### Con el PC tranquilo (0-1 procesos `clang`/`lld`/`ninja`; base de assets en un hilo, `488825e`)

| | Extraer, primero (= 3.0.2) | Directo, primero | Extraer, siguiente | Directo, siguiente |
|---|---|---|---|---|
| Assets listos | 4,83 / 4,85 / 4,74 s | **0,15 / 0,15 s** | 0,17 / 0,17 s | 0,16 / 0,15 s |
| Renderizador listo | 8,54 / 8,09 / 8,02 | 3,65 / 3,30 | 3,48 / 3,54 | 3,54 / 3,46 |
| Sistemas del juego creados | 9,81 / 9,32 / 9,32 | 5,85 / 5,42 | 4,74 / 4,80 | 5,62 / 5,53 |
| Escena leída | 11,51 / 11,08 / 10,85 | 7,56 / 7,09 | 6,28 / 6,34 | 7,20 / 7,00 |
| Modelos (fase, 8 hilos) | 2,54 / 2,48 / 2,75 | 2,70 / 2,86 | 2,46 / 2,43 | 2,70 / 2,65 |
| **Escena lista** | 19,31 / 18,35 / 18,81 | **14,74 / 14,37** | 13,95 / 13,77 | 14,04 / 14,08 |
| **Ventana del juego en pantalla** | 23,50 / 22,47 / 25,15 | **19,52 / 18,84** | 18,21 / 18,00 | 17,91 / 19,23 |
| Disco en `Games/PuertoEsmeralda_8` | 1449,9 MB (3818 archivos) | **0,0 MB** (`.crpack_direct`) | 1449,9 MB | 0,0 MB |

- Primer arranque: **−4,3 s hasta la escena lista** (18,81 → 14,56 de mediana, −23 %) y unos −4 s hasta la ventana del
  juego: es lo que tardaba en descomprimir (`Assets descomprimidos: 1449 MB en 4,68 s`). Montar el paquete: 0,02-0,06 s.
- Disco: **−1,45 GB** (el juego ocupa solo su `.crpack`, 116 MB, en vez de 116 MB + 1450 MB).
- Arranques siguientes: iguales dentro del ruido (directo 14,04 / 14,08 frente a 13,95 / 13,77). Medido antes del
  recorrido en paralelo de la base de assets: la fase *Sistemas del juego creados* tardaba 0,8 s más en directo (las
  2027 cabeceras de modelos descomprimen el principio de cada archivo en un hilo); los modelos, la escena y lo demás,
  igual. Ver abajo la medida con el recorrido en paralelo.
- Juega igual: en los dos modos el mismo estado tras cargar (993 modelos; VRAM: imágenes 542 MB, buffers 656 MB,
  texturas 22-30 MB), las 36 misiones de los scripts de C++, el HUD y la misión 1; ningún error ni aviso nuevo en el
  registro. La ventana de arranque enseña el progreso igual (capturas con `captura.ps1`: "Iniciando Vulkan 12 %",
  "Cargando modelos (876/993) 76 %"); en directo la fase "Abriendo el paquete" dura 0,02-0,06 s y no se llega a ver. La
  ventana del juego no se puede capturar con PrintWindow (sale en blanco): comparar a la vista queda en las pruebas a
  mano.

### Con el PC cargado (11-15 procesos de compilación de otros agentes y la mía; base de assets en un hilo)

| | Extraer, primero | Directo, primero | Extraer, siguiente | Directo, siguiente |
|---|---|---|---|---|
| Assets listos | 7,04 / 5,57 s | 0,19 / 0,17 s | 0,30 / 0,28 s | 0,17 / 0,21 s |
| Escena lista | 36,86 / 34,94 | 29,60 / 33,79 | 30,42 / 24,75 | 28,76 / 26,32 |
| Ventana del juego en pantalla | 65,82 / 43,41 | 38,30 / 44,31 | 39,27 / 33,36 | 41,84 / 34,72 |

Con carga hay mucho más ruido (la ventana tarda de 33 a 66 s), pero la diferencia del primer arranque es la misma: lo
que tarda en descomprimir (5,6-7,0 s con carga). Quitando eso, las fases que siguen tardan lo mismo en los dos modos.

Pasar de extraer a directo con la carpeta descomprimida de antes (`d-tras-extraer`): montado en 0,058 s; la carpeta de
1,45 GB se apartó y se borró en segundo plano durante esa partida.

Base de la 3.0.2 (`informes/base-302-puerto.txt`, el proyecto abierto con `--project`, sin paquete ni caché de texturas
del juego exportado): escena lista 35,89 s, ventana 40,06 s. No es comparable con el juego exportado (allí los modelos
tardan 25 s porque no hay `TextureCache/`).

### Con el recorrido en paralelo de la base de assets (`7c0a412`)

`AssetDatabase::refresh` lee ahora las cabeceras en hasta 8 hilos. Medido con el mismo juego exportado y el reproductor
nuevo; la carga es la de `medir.ps1` (núcleos que usaron de media los compiladores durante la prueba, más el proceso
ajeno de antes).

Con el PC tranquilo (compiladores: 0 y 1,6 núcleos):

| | Directo, primero | Directo, siguiente | Antes (un hilo): directo primero / siguiente |
|---|---|---|---|
| Sistemas del juego creados − Renderizador listo | **1,15 s** | **1,34 s** | 2,20 / 2,12 · 2,08 / 2,07 s |
| Escena lista | **13,42** | **13,12** | 14,74 / 14,37 · 14,04 / 14,08 |
| Ventana del juego en pantalla | 20,65 | 16,96 | 19,52 / 18,84 · 17,91 / 19,23 |

Con la misma carga en los dos modos (compiladores: 3,2-3,9 núcleos), una tras otra:

| | Extraer, siguiente (3) | Directo, siguiente (3; el 1.º justo tras cambiar de modo) | Extraer, primero |
|---|---|---|---|
| Sistemas − Renderizador | 1,25 / 1,26 / 1,21 s | 1,39 / 1,33 / 1,61 s | 1,68 s |
| Escena lista | 16,64 / 16,61 / 16,51 | 15,92 / 17,00 / 16,17 | 26,29 (descomprimir: 6,1 s) |
| Ventana del juego en pantalla | 23,83 / 23,93 / 23,78 | 23,33 / 23,95 / 20,33 | 33,92 |

- La fase que tardaba 0,8 s más en directo queda en +0,1-0,3 s frente a extraer (1,15-1,61 s frente a 1,21-1,26 s);
  en extraer no cambia (allí no era la lectura de las cabeceras lo que tardaba). Los arranques siguientes quedan
  iguales en los dos modos dentro del ruido, y el primero en directo, **~5 s antes** que el de la 3.0.2 (13,4 s frente a
  18,4-19,3 s con el PC tranquilo).
- En frío (`p-d-sig-1`: la primera partida tras más de una hora de compilaciones con poca memoria libre, el paquete ya
  no estaba en la caché del sistema y se lee del HDD): escena lista 19,34 s, con el renderizador en 7,53 s (cachés de
  Vulkan y del driver) y la fase de sistemas en 2,67 s. No hay medida en frío del modo extraer para comparar (allí se lee
  del SSD).

Logs: `informes/pack-p-*.txt`.

Limpieza: al terminar se borró `%LOCALAPPDATA%/Cramion/Games/PuertoEsmeralda_8` (la carpeta de datos de estas pruebas;
no quedaba ninguna `PuertoEsmeralda_8.*`). Quedan el registro (`Logs/PuertoEsmeralda_8.log`) y las preferencias
(`Saves/PuertoEsmeralda_8.prefs`) de `--instance 8`, y el juego exportado en `v31-tanda/PuertoEsmeralda-export`.

## Pruebas

**CramionPackTests** (`CramionCore/tests/PackTests.cpp`, etiqueta `rapidos`): 107 comprobaciones, 0 fallos. Las nuevas
del modo directo (bloque "Modo directo (3.1)"):
- montar y leer: existe, tamaños y carpetas del paquete; nada descomprimido (solo `.crpack_direct`); un archivo entero
  (`readFile`), uno vacío, uno grande por trozos (`vfs::ifstream`, 2,5 MiB, más que `kWholeReadLimit`), buscar hacia
  delante y hacia atrás, modo texto como `std::ifstream` (`\r\n`), sin distinguir mayúsculas en Windows;
- paquete y disco juntos: lo que no está en el paquete sale del disco; `directory_iterator` y
  `recursive_directory_iterator` juntan los dos (cada archivo una vez);
- **archivo que falta**: no existe, no se abre, `file_size` da error, `localPath` vacío;
- **rutas con `..`**: dentro de la carpeta se normalizan y fuera no ven el paquete; **rutas con `..` o absolutas en el
  índice** (`../../../vac.dat`, `C:/Assets/va.dat`, `/Assets/vaci.dat`, con la suma final rehecha): el paquete no se
  abre;
- `localPath` saca el archivo verificado y lo apunta en el manifiesto; el siguiente arranque lo reutiliza; un paquete
  nuevo empieza de cero; del modo directo al extraer y del extraer al directo;
- **8 hilos a la vez** (60 lecturas cada uno: enteros, trozos con saltos, enteros grandes y `localPath`): sin errores
  ni fallos apuntados;
- **paquete de antes de la 3.0 sin CRPX** (recortado tras el índice): se monta y se lee igual, entero y por trozos;
- **archivo dañado** (un byte cambiado en dos archivos): las lecturas fallan (no dan basura) entero y por trozos,
  tampoco se saca a disco, el siguiente arranque usa el modo extraer (`.crpack_fallback`), un paquete nuevo vuelve a
  probar el directo, el modo extraer también lo detecta y el aviso propio recibe la ruta;
- el modo: `directo`/`extraer` como texto, `pack.Mode` del `CVars.json` del paquete y `pack_mode=` de `game.ini`.

**ctest -L rapidos -LE gpu** (74 pruebas, `bajo.sh`, -j 3): 72 pasan a la primera con la máquina
cargada; `CramionNetworkTests` (1 de 206: "secuenciado y no fiable", tiempos de red) y `CramionWorldPartitionTests`
("frame con las 20000 cargadas": 2,67 ms con un límite de 2 ms) fallaron por tiempo y **pasan solos** (`bajo.sh ctest
-R`, 93 s y 67 s). Este bloque no toca la red; en WorldPartition solo pasa a `vfs::` la lectura de las celdas en disco,
que no está en ese frame.

**CramionBuildConfigTests** (etiqueta `editor`): TODO OK, con las comprobaciones nuevas (*Leer el paquete* sobrevive y por
defecto es directo; `pack_mode=extraer` en `game.ini` solo con *Extraer*; el aviso sale para el script que lee
`Games/<juego>` y no para uno que solo nombra `"Games"` ni para uno que solo abre archivos). La misma búsqueda sobre las
copias de `v31-tanda`: en Horizonz sale `Scripts/EditorTexturas.cpp`; en PuertoEsmeralda, nada.

**Juego exportado real** (PuertoEsmeralda en el escritorio oculto, `--mute --instance 8`): más de 20 arranques entre los
dos modos (ver *Medidas*): arranca, carga los 993 modelos, corre los scripts de C++ y llega a *Ventana del juego en
pantalla* en los dos; mismo estado de VRAM y ningún error ni aviso en el registro.

**Compilado**: CramionEditor, CramionPlayer, CramionScriptHost, cramion_pack_tool y las 74 pruebas rápidas (Windows,
build-rm). Android: `cramion_android_arm64-v8a` y después
`cramion_android_armeabi-v7a` (de uno en uno, compilación completa en `build-android*`): **los dos compilan** (EXIT 0;
`build-rm/android/<abi>/libmain.so` de 32,4 MB y 24,9 MB tras quitar los símbolos). `Vfs.cpp`, `PackMount.cpp` (con
`pread64`/`lseek64`) y `AssetDatabase.cpp` sin avisos; en el resto de archivos tocados, solo avisos que ya había
(`-Wmissing-field-initializers` de VisualScript, `readBytes` sin usar en RenderSync, `registry` en Scripting...). **No
hay ningún móvil conectado a este PC**: en Android no se ha ejecutado nada (ver *Pruebas a mano*).

## Pendiente y por qué

- **Android en un móvil**: no hay ningún móvil conectado a este PC, así que el modo directo en Android solo está
  compilado (ver *Pruebas*), sin probar. El código lee el paquete dentro del APK con `AAsset_openFileDescriptor64`
  (`/proc/self/fd/N` + desplazamiento; `assets/` va sin comprimir en el APK y en el AAB) o el `.obb`; si el paquete
  estuviera comprimido dentro del APK, vuelve solo al modo extraer. Ver *Pruebas a mano*.
- **Vídeo sin `AVIOContext` / `IMFByteStream`**: los vídeos se sacan a disco la primera vez que se reproducen
  (verificados, una sola vez por paquete) y FFmpeg o Media Foundation los abren por su ruta. Leerlos del paquete en su
  sitio pide dos implementaciones (FFmpeg y el `IMFByteStream` de Media Foundation, con búsqueda y lecturas
  asíncronas) para pocos archivos que además ya están comprimidos: no compensaba en este bloque.
- **Scripts de C++ que leen la carpeta por su cuenta**: los scripts corren en otro proceso (`CramionScriptHost`) y
  usan `std::ifstream`/`std::filesystem` directamente; en modo directo no ven lo que está en el paquete. El motor no
  puede interceptarlo. Solución: *Leer el paquete: Extraer* en la configuración (o `pack_mode=extraer`); a futuro, una
  API de scripts para leer assets (`Assets.read`...).
- **CppScripts.cpp sin pasar a `vfs::`**: solo busca la DLL y sus informes (junto al .exe, fuera del paquete) y lo
  está cambiando v31-cpp; tocarlo aquí solo traería conflictos.
- **Servidor dedicado**: sigue descomprimiendo su `.crpack` en `%LOCALAPPDATA%/Cramion/Servers` (no cambia
  `ServerMain.cpp`): arranca una vez y no es donde molestaba el primer arranque. Usa el mismo código de lectura, así
  que pasarlo al modo directo es llamar a `PackMount` como el reproductor.
- **Linux**: no se compila en esta máquina. La parte POSIX (`pread`, sin distinguir mayúsculas solo en Windows) se
  compila en Android.
- La escena de PuertoEsmeralda (32,5 MB de JSON) se lee entera al recorrer la base de assets solo para sacar su
  `uuid` (también en modo extraer). No es de este bloque; leer solo el principio ahorraría ~0,5 s en cada arranque.

## Riesgos

- **Horizonz**: `Scripts/EditorTexturas.cpp` busca las texturas base en
  `%LOCALAPPDATA%/Cramion/Games/<juego>/Assets/Textures/Bloques`. En modo directo esa carpeta no tiene los assets: el
  editor de texturas del Market no encontraría las texturas del juego. Desde la revisión, con *Leer el paquete: Directo*
  (lo de por defecto) la exportación (y `cramion_pack_tool`) **lo exporta con *Extraer*** y lo dice en el resumen: busca
  en los scripts de C++ del proyecto los que nombran `"Games"` y abren o miran archivos con la biblioteca estándar (en la
  copia de Horizonz sale justo `Scripts/EditorTexturas.cpp`). Solo *Directo siempre* lo deja en directo. `UISonidos.h`
  no está afectado: mira la carpeta del proyecto por `__FILE__` (con lista de respaldo), igual en los dos modos, como
  los scripts de PuertoEsmeralda. El aviso es una heurística: un script que arme la ruta de otra forma no sale.
- Lo que el juego escribe en su carpeta de datos no tapa a lo que viene en el paquete (las lecturas miran primero el
  paquete). Un juego que reescribe a propósito archivos de su paquete en marcha necesita *Extraer* (ya lo decía
  `verify_assets=none`).
- Un fallo de lectura en mitad de la partida (paquete dañado) deja ese asset sin cargar en esa partida (sale en el
  registro) y el siguiente arranque descomprime; en la 3.0 se detectaba al arrancar. Con un paquete dañado de verdad,
  el modo extraer también falla, como antes.
- La capa virtual cambia ~90 archivos de lectura de forma mecánica (mismas llamadas, otro espacio de nombres). Sin
  nada montado (editor, `--project`, servidor, modo extraer) son las funciones de `std::filesystem` de siempre, con el
  coste de mirar una lista vacía de montajes. Con montaje: claves sin distinguir mayúsculas en Windows (ASCII y
  Latin-1); un nombre con mayúsculas fuera de ese rango que solo difiera en eso no se encontraría (en disco sí).
- `AssetDatabase::refresh` lee ahora las cabeceras en varios hilos (hasta 8) también en el editor; el resultado no
  depende de los hilos (repetidos en el orden del recorrido), pero los avisos de archivos dañados pueden salir en otro
  orden.
- `std::filesystem::equivalent` pasa a `vfs::equivalent` en Scripting/DataPackApi/PrefabNesting/Blueprint: con algo
  montado compara por ruta dentro del paquete.
- Juego instalado en un disco duro con `%LOCALAPPDATA%` en un SSD (como aquí): en directo las lecturas van al HDD. Son
  116 MB comprimidos en vez de 1,45 GB y la caché del sistema los guarda tras la primera partida, pero en frío la base de
  assets tardó 1,3 s más (ver *En frío*); el modo extraer lee del SSD a cambio de 1,45 GB y de descomprimir al primer
  arranque.
- armeabi-v7a (32 bits): las lecturas de los archivos usan `pread64`, pero el índice (y el modo extraer, como antes) se
  lee con `std::ifstream`; paquetes o APK de más de 2 GB en 32 bits no están probados (los OBB de Google Play no pasan
  de 2 GB).

## Pruebas a mano

GPU (escritorio oculto, `oculto.ps1`/`captura.ps1`, `--mute`):
1. PuertoEsmeralda exportado (`v31-tanda/PuertoEsmeralda-export`): jugar unos minutos en modo directo y en modo
   extraer (`CRAMION_PACK_MODE`) y comparar a la vista (la ventana del juego no se puede capturar con PrintWindow).
2. Un juego con vídeo (`VideoPlayer`) y otro con música larga en streaming: que suenen/se vean en directo y que el
   vídeo quede una sola vez en `Games/<juego>/Assets/...`.
3. Un juego con un `.datapack` dentro de `Assets` y `DataPack.load`: se saca a disco una vez y carga.
4. Un juego con mods (`mods=1`): los archivos del mod van a `Assets/Mods/<id>` en disco y no tapan los del paquete.
5. Paquete dañado: cambiar un byte del `.crpack` en una copia; la partida avisa en el registro, el arranque siguiente
   usa el modo extraer y este a su vez avisa de que el paquete está dañado (como en la 3.0).
6. Un juego exportado con la 3.0.2 (con su carpeta ya descomprimida) y el reproductor nuevo: arranca en directo, la
   carpeta vieja se aparta y se borra sola.

Editor:
7. *Archivo > Exportar juego* de un proyecto: el resultado debe ser igual que antes (el código está en
   `ExportPack.cpp`); *Configuraciones de compilación > Leer el paquete* en *Extraer* escribe `pack_mode=extraer`.
8. Abrir un proyecto grande: la base de assets se recorre en varios hilos (debe abrir igual o más rápido).

Android (no hay móvil conectado en este PC):
9. Exportar un APK (salida APK, sin OBB) y abrirlo: el registro debe decir `[Paquete] Modo directo` y no debe haber
   copia en los datos de la app. Probar también con *Assets aparte en un OBB* y con un AAB instalado desde Play
   (interno). Si sale `No se pudo abrir el paquete en su sitio (comprimido dentro del APK)`, el empaquetado comprimió
   `assets/`: se descomprime como antes.
10. armeabi-v7a (32 bits): el mismo APK en un móvil de 32 bits.

Horizonz:
11. Exportarlo con *Leer el paquete: Directo*: el resumen dice que `Scripts/EditorTexturas.cpp` lee la carpeta del
    juego y que se exporta con *Extraer*; `Game/game.ini` lleva `pack_mode=extraer` y el editor de texturas del Market
    encuentra las texturas base como en la 3.0. Con *Directo siempre*: sin `pack_mode` y el aviso.

## Revisión

Revisor independiente (10/12), sobre `git diff bb15735...v31-pack` (el `main` local de este clon sigue en la 2.8.0:
la base de verdad es `bb15735`, 3.0.2): 103 archivos, +4736/−735. Volví a buscar a mano todas las lecturas del runtime
que no pasan por `vfs::` (`CramionCore/src`, `CramionFX/src`, `CramionEditor/player` y lo del editor que entra en el
reproductor: `std::ifstream`, `fopen`/`_wfopen`, `std::filesystem::*` y alias `fs::`, `CreateFileW`, `mmap`, stb,
miniaudio, assimp/ufbx, decodificadores de vídeo) y repasé seguridad, hilos, modos, Android y la exportación.

### Encontrado y arreglado
1. **Decals con textura del paquete (modo directo)**. `VulkanRenderer::loadDecalTexture` comprobaba la textura con
   `std::filesystem::is_regular_file` antes de leerla (ya por `vfs::readFile`): en modo directo la textura de un decal
   nunca existía, RenderSync apuntaba la ranura -1 y el decal no salía (era la única comprobación así que quedaba en
   `CramionFX`/`CramionCore`). Ahora `vfs::is_regular_file` (una línea; archivo compartido). Sin prueba automática: hace
   falta la GPU y PuertoEsmeralda no tiene decals (va a *Pruebas a mano*).
2. **Scripts que leen `Games/<juego>` (Horizonz)**. Con el valor por defecto (*Directo*) solo había un aviso en el
   resumen de la exportación: reexportar Horizonz sin mirarlo dejaba el editor de texturas del Market sin sus texturas
   base. Ahora `exportPackMode` (`ExportPack.h/.cpp`): con *Directo* y algún script de `scriptsReadingGameFolder`, el
   juego se exporta con *Extraer* (`pack_mode=extraer` en `game.ini`, como hasta la 3.0) y el resumen lo dice; la opción
   nueva *Directo siempre* (`pack_mode` 2, al final del combo y del rango del JSON) lo deja en directo y solo avisa. Lo
   usan *Exportar juego* (`EditorExport.cpp`) y `cramion_pack_tool`. Manual (`exportar.html`) y pruebas actualizados;
   probado también de punta a punta con `cramion_pack_tool` (ver *Pruebas de la revisión*).
3. **UV de lightmap de un `.crbake` dentro del paquete**. Los trozos UVLY van detrás de las páginas y
   `LightmapUvSet::load` reabría el archivo en cada pieza e iba a su posición: en modo directo (un `.crbake` de más de
   1 MiB va por trozos) cada pieza descomprimía y verificaba el `.crbake` desde el principio. Medido (bloque temporal en
   CramionPackTests, no subido): `.crbake` de 19,3 MB con 200 piezas, **las 200 cargas: 3222 ms → 0,8 ms** (abrirlo,
   con la lectura de los trozos: 127 ms). Ahora, si el `.crbake` está en el paquete, `loadBakedLighting` se queda los
   bytes de cada trozo UVLY al leerlo (van en orden: sin volver atrás) en `LightmapUvSet::Source::bytes` (campo nuevo, al
   final del struct); del disco (modo extraer, editor) sigue como antes. Prueba nueva en CramionPackTests. A cambio,
   en directo esos trozos (comprimidos) quedan en memoria mientras la iluminación esté cargada: lo que ocupan los UVLY
   en el `.crbake`, sin las páginas. Un `stored` mayor que el archivo (la suma de la tabla dio la vuelta) cuenta como
   `.crbake` dañado en vez de pedir una reserva enorme.

### Revisado y correcto (sin cambios)
- **Lecturas que se saltan la capa**: fuera de lo de arriba, solo quedan las que no son assets del juego (guardados,
  Prefs, mods y DataPacks del jugador, diario de DataPacks, cachés de vídeo y de terreno lejano, informes de cierre,
  `game.ini`/banner/DLL junto al .exe, shaders del motor y caché de pipelines, `/proc`, Steam, XR) y código solo del
  editor (Importer, FileWatcher, `extractModelMaterials`, `collectDependencies`, `generatorTexturesCurrent`/
  `writeGeneratorTextures`, CrwPack). Ningún ajuste que el juego guarde en marcha va a su carpeta de datos (lo taparía
  el paquete): accesibilidad y gráficos van a `Saves`, las CVars y las acciones de entrada solo las guarda el editor.
- **Seguridad**: rutas del índice con `..`, absolutas o con unidad (`safeRelative`), desplazamientos y tamaños fuera
  del paquete (`readPackIndex` y `readAt` con límites), tamaños descomprimidos enormes (reserva dentro de `try` en
  `readInto`/`PackArchive::read`; de una vez solo hasta 64 MiB comprimidos y el frame tiene que dar justo el tamaño;
  por trozos, bloque de 4 KiB a 1 GiB de las sumas), rutas pedidas con `..` (se normalizan; fuera de la carpeta no ven
  el paquete).
- **Hilos**: lecturas posicionales (`OVERLAPPED` con un evento por hilo; `pread64`), descompresor y memoria por hilo,
  montajes con `shared_mutex`, aviso de fallo con su candado; `local()` saca de uno en uno (con su candado).
- **Modos y vuelta atrás**: no abre / no monta / el proyecto montado no abre → extraer, dicho en el registro; lectura
  fallida → `.crpack_fallback` → el siguiente arranque extrae; paquete nuevo → directo otra vez; directo↔extraer apartan
  y borran en segundo plano (también restos `.old-*` de otros arranques). Paquetes sin CRPX: checksum de zstd.
- **Android**: el `.crpack` va guardado sin comprimir en el APK (`ZipWriter::addFile` lo almacena tal cual) y en el AAB
  (`uncompressedGlob: assets/**`), así que `AAsset_openFileDescriptor64` vale; en armeabi-v7a `pread64`/`lseek64`.
- **Pruebas**: no se relajó ningún umbral ni se tocó ninguna prueba que ya hubiera (solo se añaden). Las del modo
  directo comprueban de verdad lo que dicen (contenido byte a byte, fallos esperados, el manifiesto en disco); las de
  la revisión fallan sin su arreglo (la del `.crbake` mira `Source::bytes`; las de `exportPackMode`, la línea de
  `game.ini`).

### Riesgos que añade la revisión (además de los de arriba)
- **Vídeos y `.datapack` dentro del paquete**: se sacan a disco la primera vez que se usan, en el hilo que los pide
  (`VideoSystem::open` en el hilo del juego; `DataPack.load`). Con un vídeo grande, la primera reproducción tiene un tirón
  (leer, verificar y escribir el archivo); en modo extraer eso se pagaba al arrancar, con todo lo demás. Después se
  reutiliza mientras el paquete no cambie. Si molesta: sacarlos en segundo plano al montar (no hecho: cambia
  `PlayerMain.cpp` y saca vídeos que quizá no se vean).
- **El `.crpack` queda abierto mientras corre el juego** (Windows: sin compartir escritura; sí borrar/renombrar). Un
  actualizador que lo reescriba en su sitio con el juego abierto falla; renombrar y reemplazar funciona (el juego sigue
  con el viejo hasta cerrarse). En modo extraer el paquete solo se abría al arrancar.
- *Directo* deja de ser "siempre directo": un proyecto con un script que nombre `"Games"` y use `exists(`,
  `ifstream`... sale con *Extraer* (lo de la 3.0, sin regresión) aunque no lo necesite; para eso está *Directo siempre*.
  En los proyectos del usuario solo sale Horizonz (`Scripts/EditorTexturas.cpp`); Last Mision, LastRide y
  PuertoEsmeralda quedan en directo. (Búsqueda en solo lectura sobre `Cramion Projects`: en `v31-tanda` no hay copia
  de Horizonz.)
- **Paquetes de antes de la 3.0 (sin CRPX) con el reproductor nuevo**: un archivo de más de 1 MiB leído solo en parte
  no se verifica (sin sumas por bloque, zstd solo comprueba al cerrar el frame); en extraer se verificaba entero al
  arrancar. Solo pasa si se mezcla un reproductor 3.1 con un paquete viejo (la exportación saca siempre los dos
  juntos).

### Medidas propias
PuertoEsmeralda exportado (`v31-tanda/PuertoEsmeralda-export`, mismo paquete) con el reproductor de esta revisión
(`8d07786`; lo que cambió después no toca este juego) copiado encima de `PuertoEsmeralda.exe`; `medir.ps1` (escritorio oculto, `--mute --instance 8`, modo con
`CRAMION_PACK_MODE`), una tras otra y con el PC tranquilo (0 procesos de compilación durante todas). Segundos desde que
arranca el proceso; logs en `v31-tanda/informes/pack-rev-*.txt`.

| | Extraer, primero | Extraer, siguiente | Directo, primero | Directo, siguiente | Directo justo tras extraer |
|---|---|---|---|---|---|
| Assets listos | 9,68 (1.º de la tanda) / 4,86 | 0,16 / 0,16 | **0,15** | 0,14 / 0,15 | 0,16 (montado en 0,025 s) |
| Renderizador listo | 13,59 / 7,98 | 3,33 / 3,37 | 3,24 | 3,26 / 3,27 | 3,28 |
| Sistemas − renderizador | 1,09 / 1,04 | 1,07 / 1,06 | 1,15 | 1,15 / 1,15 | 1,14 |
| **Escena lista** | 23,55 / 17,70 | 12,97 / 13,13 | **12,42** | 12,56 / 12,47 | 12,53 |
| **Ventana del juego en pantalla** | 27,92 / 21,54 | 16,99 / 17,13 | **16,08** | 16,20 / 16,17 | 16,17 |
| Disco en `Games/PuertoEsmeralda_8` | 1449,9 MB (3818 archivos) | 1449,9 MB | **0,0 MB** (1 archivo) | 0,0 MB | 0,0 MB |

- Primer arranque: **−5,3 s hasta la escena lista** frente al extraer con el paquete en la caché del sistema (17,70 →
  12,42; descomprimir: 4,72 s) y −11,1 s frente al primer extraer de la tanda (23,55; descomprimir: 9,52 s,
  probablemente con el paquete aún fuera de la caché del sistema). Disco: −1,45 GB. Arranques siguientes: directo
  12,47-12,56 frente a extraer 12,97-13,13 (−0,5 s); la fase que abre la base de assets (renderizador → sistemas),
  +0,07-0,1 s en directo. Pasar de extraer a directo no cuesta nada visible (12,53).
- Mismo estado en los ocho arranques: 993 modelos, VRAM con imágenes 542 MB, buffers 656 MB, texturas 21-22 MB; ningún
  error ni aviso en el registro (solo la línea de siempre de `VK_EXT_device_fault`).
- Ventana de arranque en directo (`captura.ps1`, una captura cada 0,4 s, 35 capturas; tiempos de la captura):
  "Iniciando Vulkan 12 %" (0,1 s: la fase de los assets, 2-12 %, ya pasó: dura 0,15 s), "Compilando shaders 13 %"
  (1,4 s), "Listo 36 %" (fin del renderizador, 4,0 s), "Cargando modelos (314/993) 50 %" (4,8 s), "Cargando modelos
  (964/993) 80 %" (7,0 s), "Subiendo modelos y texturas a la GPU 85 %" (9,6 s): la barra avanza siempre y el texto
  sigue a cada fase. (El "Listo" del final del renderizador ya estaba en la 3.0.2: `VulkanRenderer.cpp`,
  `report(1.0f, "Listo")`.)
- `.crbake` en el paquete (arreglo 3): ver arriba (3222 ms → 0,8 ms con 200 piezas).
- Limpieza: borrada `%LOCALAPPDATA%/Cramion/Games/PuertoEsmeralda_8` (y no quedó ninguna `PuertoEsmeralda_8.*`).
  `PuertoEsmeralda/PuertoEsmeralda.exe` de la copia exportada es ahora el reproductor de la revisión.

### Pruebas de la revisión
- **CramionPackTests**: 113 comprobaciones, 0 fallos (las 107 de antes y 6 nuevas: un `.crbake` v4 de 2 MiB con 6
  disposiciones dentro de un paquete montado; se lee por trozos, cada pieza tiene ya sus bytes al abrirlo y sus UV son
  las guardadas; leído del disco sigue perezoso).
- **CramionBuildConfigTests**: todo OK con 6 comprobaciones nuevas (`exportPackMode`: *Directo* con un script que lee
  `Games/<juego>` da `pack_mode=extraer` y el aviso; *Directo siempre*, solo el aviso; *Extraer*, nada extra; sin
  scripts así, nada; `pack_mode` 2 sobrevive y un 7 se recorta a 2).
- **ctest -L rapidos -LE gpu**: **74 de 74** a la primera, dos veces (54-55 s, `bajo.sh`, -j 3, con todo recompilado:
  `cramion_tests_rapidos`; la segunda con el código final de la revisión).
- **`cramion_pack_tool` de punta a punta** (proyecto mínimo en el scratchpad con `Scripts/Lee.cpp` y `Scripts/Lee2.cpp`
  que nombran `"Games"` y usan `exists(`; `--pack-only --no-textures --no-batching`): sin `BuildConfigs.json`
  (*Directo*) sale el aviso con los dos scripts y `game.ini` lleva `pack_mode=extraer`; con `pack_mode` 2 (*Directo
  siempre*), el aviso y ninguna línea `pack_mode`; con `pack_mode` 1 (*Extraer*), sin aviso y una sola
  `pack_mode=extraer`. El aviso decía "parece" con dos scripts: ahora concuerda (parece/parecen, necesita/necesitan).
- **Compilado** con el código final (build-rm, Windows): CramionPlayer, CramionEditor, cramion_pack_tool y las 74
  pruebas rápidas. **Android**: `cramion_android_arm64-v8a` y después `cramion_android_armeabi-v7a` con `compila.sh`,
  dos veces (la última tras el límite del `.crbake`): los dos compilan (`libmain.so` de 32,4 MB y 24,9 MB); en lo
  tocado, ningún aviso nuevo (los dos que salen, `-Wswitch` en `VulkanRenderer.cpp:10209` y `registry` sin usar en
  `Scripting.cpp`, no son de líneas de este bloque).
- **GPU** (escritorio oculto): 8 arranques de PuertoEsmeralda en los dos modos y una captura de la ventana de arranque
  (ver *Medidas propias*); y dos de humo con el reproductor final (`pack-rev-final-*.txt`, con mi compilación de
  Android en marcha: no son medidas; el primero tras cambiar el `.exe` rehace la caché de shaders del driver,
  renderizador en 8,8 s): los dos modos llegan a *Ventana del juego en pantalla* sin errores ni avisos.

### Pruebas a mano que añade la revisión
12. Un juego con decals (textura en `Assets`) exportado en directo: los decals se ven (antes de la revisión no salían
    en directo; en extraer, sí).
13. Un juego con iluminación horneada (`.crbake` con UV de lightmap generadas) exportado en directo: los modelos con
    lightmap cargan igual de rápido que en extraer y se ven igual.
14. Exportar Horizonz con *Directo* (ver 11) y con *Directo siempre*: con el primero `game.ini` lleva
    `pack_mode=extraer`; con el segundo, no.

### Pendiente tras la revisión
- Las pruebas a mano 12-14: en `v31-tanda` no hay copia de un proyecto con decals, con horneado ni de Horizonz, y los
  proyectos del usuario son de solo lectura (exportar escribe cachés en su `Library`). La regla de los scripts está
  probada en CramionBuildConfigTests y con `cramion_pack_tool`; la búsqueda, sobre los proyectos del usuario (solo sale
  Horizonz).
- Lo de *Pendiente y por qué* de arriba sigue igual (Android en un móvil, vídeo sin `AVIOContext`, servidor dedicado,
  Linux).
