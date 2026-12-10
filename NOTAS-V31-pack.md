# Tanda 3.1, bloque v31-pack: paquete sin descomprimir

Rama `v31-pack` (desde `main` = bb15735, 3.0.2). ROADMAP 3.5, P1: el juego exportado lee sus assets directamente del
`.crpack` en vez de descomprimirlo entero al primer arranque.

## Entrada para el CHANGELOG

### Añadido
- **Paquete sin descomprimir (modo directo)**. El juego exportado lee los assets del `.crpack` en su sitio: el primer
  arranque no espera a descomprimir y el disco no guarda el paquete dos veces. Cada archivo sale del paquete cuando se
  lee, verificado con su XXH64 (los grandes, por trozos, bloque a bloque con las sumas CRPX de la 3.0), desde varios
  hilos a la vez. En Android se lee dentro del APK (va sin comprimir en el zip) o del OBB.
- Capa de archivos virtual (`CramionFX/core/Vfs.h`): `vfs::ifstream`, `exists`, `file_size`, `directory_iterator`... que
  miran primero el paquete montado y después el disco. Todas las lecturas del runtime pasan por ella: escenas, prefabs,
  modelos (también los que lee assimp), texturas e imágenes (stb desde memoria), sonidos (miniaudio con un `ma_vfs` que
  lee del paquete, también la música por trozos), terrenos, mundos de bloques, navegación, horneados, scripts visuales,
  localización, DataPacks y mods.
- Lo que necesita un archivo de verdad (vídeos para FFmpeg/Media Foundation, un `.datapack` que viene dentro del juego) se
  saca a disco la primera vez que se usa, verificado, y se reutiliza mientras el paquete no cambie.
- CVar `pack.Mode` (`directo` por defecto / `extraer`), `pack_mode=` en `game.ini`, variable de entorno
  `CRAMION_PACK_MODE` y, en *Configuraciones de compilación*, **Leer el paquete** (*Directo* / *Extraer*).
- `cramion_pack_tool <proyecto> <carpeta>`: exporta para Windows sin abrir el editor, con el mismo paquete que *Exportar
  juego* (el código de la exportación está ahora en `CramionEditor/src/ExportPack.cpp` y lo usan los dos).

### Cambiado
- Si el paquete no se puede abrir o montar, el juego vuelve solo al modo extraer (lo de la 3.0) y lo dice en el registro.
  Si una lectura falla (paquete dañado, error de disco) se apunta y el siguiente arranque descomprime ese paquete; con un
  paquete nuevo vuelve a probar el modo directo.
- Al pasar de un modo a otro, lo descomprimido antes se aparta y se borra en segundo plano.
- Los paquetes de antes de la 3.0 (sin sumas) y los juegos ya exportados se siguen leyendo (en su sitio, con el checksum
  de zstd de cada archivo).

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
  batching, texturas BC, texturas de móvil, shaders de Android, vídeos), sacada de `EditorExport.cpp`.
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

Editor: `EditorExport.cpp` usa `ExportPack` (sin cambio de comportamiento), `BuildConfig.h/.cpp` y
`EditorBuildConfigs.cpp` (Leer el paquete, `pack_mode` al final del struct y del JSON).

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
| game.ini | `pack_mode=` | `directo`, `extraer` | Lo escribe *Leer el paquete* (solo `extraer`). Manda sobre la CVar. |
| Entorno | `CRAMION_PACK_MODE` | `directo`, `extraer` | Para probar. Manda sobre game.ini. |
| Carpeta | `.crpack_direct` | id del paquete | La carpeta de datos está en modo directo. |
| Junto a la carpeta | `<carpeta>.crpack_fallback` | id del paquete | Ese paquete falló en directo: el siguiente arranque extrae. |
| Configuración de compilación | `pack_mode` (JSON) | 0 directo, 1 extraer | *Leer el paquete*. |

Precedencia: CVar por defecto → `CVars.json` del paquete → `game.ini` → `CRAMION_PACK_MODE` → aviso de fallo.

API C++ del motor (no de los scripts: Api.gen.h no cambia): `cramion::vfs::{mount, unmount, unmountAll, packed,
localPath, readFile, ifstream, exists, is_regular_file, is_directory, file_size, last_write_time, status, is_empty,
equivalent, directory_iterator, recursive_directory_iterator}`; `cramion::project::{PackArchive, PackMount, PackMode,
packModeFromText, packModeSetting, choosePackMode, packFallbackFile, packFallbackActive, writePackFallback}`;
`cramion::editor::{collectProjectPack, referencedImages, ExportPackJob, buildExportPack}`.

## Medidas

MEDIDAS_PENDIENTES

## Pruebas

PRUEBAS_PENDIENTES

## Pendiente y por qué

PENDIENTE_PENDIENTES

## Riesgos

RIESGOS_PENDIENTES

## Pruebas a mano

MANO_PENDIENTES
