# Notas del bloque SEGURIDAD (rama v3-seguridad)

Base: `dd0e5ca` (main, 2.8.0 sin publicar). Bloque `v3-seguridad` de la tanda 3.0 (ROADMAP 3.5): **actualizador
autentico** (solo HTTPS, SHA-256 obligatorio, firma Ed25519 de las releases y Authenticode), **paquetes de la Store con
codigo C++** (nunca se compila sin permiso), **integridad de los assets** del `.crpack` (sumas por bloque y manifiesto de
lo descomprimido, con reparacion al arrancar) y **`android:allowBackup`** como opcion de la configuracion de compilacion.
Las escenas, prefabs, `.crdata`, scripts, mundos y juegos de antes cargan igual; el `.crpack` sigue en la version 1 (las
sumas van detras del indice y un lector de antes no las ve; un paquete de antes se sigue leyendo). Sin API de scripts
nueva (no hay que regenerar el SDK). **Nada se ha visto en el editor ni con GPU**: no se abrio ninguna ventana.

Cambios de comportamiento a proposito (los pide el ROADMAP 3.5):
- El actualizador ya no instala una release **sin SHA-256** ni descarga por **http://** (salvo el modo de desarrollo
  explicito). Las releases de GitHub ya traen el SHA-256 (el `digest` que GitHub calcula de cada archivo o el
  `.sha256` que deja el empaquetado): para quien actualiza desde GitHub no cambia nada.
- `android:allowBackup` pasa de `true` (siempre) a `false` por defecto.
- El juego exportado (y el servidor dedicado) comprueba al arrancar, de forma barata, la carpeta donde descomprime su
  `.crpack` y vuelve a sacar lo que falte o haya cambiado (`verify_assets=none` en `game.ini` deja lo de antes).
- El codigo C++ de un paquete de la Store ya no se compila al instalarlo sin preguntar.

RESULTADOS: compila (Windows: `crfirma`, `CramionUpdater`, `CramionEditor`, `CramionPlayer`, `CramionServer` y las
pruebas); pasan las 5 suites tocadas (`CramionUpdateTests`, `CramionPackageCodeTests`, `CramionPackTests`,
`CramionBuildConfigTests`, `CramionAndroidBuildTests`) y `web-api/test_api.py`; `crfirma` comprueba la clave de las
releases de verdad. Sin probar en el editor, con GPU, en Linux ni en un movil Android (solo el APK que genera la
prueba).

Commits (rama `v3-seguridad`, sobre `dd0e5ca`): `9ecad9b` Store (`has_code` y la marca en la web), `15ce0bb` `.crpack`
(sumas, manifiesto y reparacion), `d25c281` configuracion de compilacion (`verify_assets`, `allowBackup`), `fa6bb24`
actualizador (HTTPS, SHA-256, Ed25519, Authenticode, `crfirma`), `c184d22` paquetes con codigo C++ y el de estas notas.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Seguridad: actualizaciones firmadas, codigo de los paquetes, integridad de los assets y copias de Android
- **Actualizador: solo HTTPS y SHA-256 obligatorio** (`Update.h`): el feed, el zip, su `.sha256` y su `.sig` solo se
  descargan por `https://` (o de un archivo local: `file:///` o una ruta, sin red; una ruta de red `\\servidor\...`
  solo en el modo de desarrollo); una direccion `http://` se rechaza con un error claro (`secureUrl`,
  `downloadPackage`, `fetchLatest`, `verifyPackage`). Una release que no publica SHA-256 (ni en el feed, ni el
  `digest` de GitHub, ni `Cramion-win64.zip.sha256` al lado) **ya no se instala**. Antes se instalaba sin comprobar
  con el aviso «La version no publica SHA-256».
- **Firma Ed25519 de las releases** (RFC 8032, `CramionUpdater/Signature.h`, con **Monocypher 4.0.2** fijado por
  SHA-256; licencia en `THIRD_PARTY_NOTICES.md`): la release publica `Cramion-win64.zip.sig` (128 cifras hexadecimales y
  el nombre, como el `.sha256`) o el campo `"signature"` del feed. **Si la release trae firma, tiene que valer** con una
  de las claves publicas que lleva el actualizador (`releasePublicKeys()`, la actual primero; al cambiar de clave se
  anade la nueva detras y las versiones viejas siguen aceptando las releases nuevas); si no vale, el zip se borra y no se
  instala nada. Una release **sin firma** se acepta con su SHA-256 y el aviso «esta version aun no trae firma Ed25519»
  (transicion), salvo con **`update.RequireSignature`** (`"require_signature": true` en `update.json`), apagado por
  defecto. La comprobacion lee el zip por trozos (`Ed25519Verifier`: SHA-512 en streaming y la ecuacion al final, como
  `crypto_ed25519_check`), sin cargar cientos de MB en memoria. La pantalla final dice que se comprobo («Paquete
  verificado con SHA-256 y firma Ed25519.»).
- **`crfirma`** (nuevo, consola, junto a los `.exe` del build): `crfirma claves <clave.key>` (par nuevo; no pisa uno que
  exista; en Windows el archivo queda solo para el propietario, SYSTEM y Administradores), `publica <clave.key>`,
  `firmar <clave.key> <archivo> [<archivo.sig>]`, `verificar <archivo> [<archivo.sig>] [--clave <hex|archivo.pub>]` (sin
  `--clave`: las claves del motor) y `authenticode <archivo.exe>`.
- **Empaquetar firmado**: `cmake --build build --target cramion_package` con `-DCRAMION_SIGN_KEY=<clave.key>` al
  configurar o la variable de entorno `CRAMION_SIGN_KEY` deja `Cramion-win64.zip.sig` (y `Cramion-linux64.tar.gz.sig` en
  Linux) junto al zip y su `.sha256`, y comprueba la firma con las claves del actualizador de ese build antes de darla
  por buena (con una clave que no es la de las releases, el empaquetado para con un error). Sin clave, el paquete sale sin firma (como
  antes) y se borra un `.sig` viejo para no subirlo con un zip nuevo (`cmake/FirmaRelease.cmake`). La clave privada
  **nunca** va en el repositorio ni en el zip.
- **Authenticode**: tras descomprimir, los `.exe` y `.dll` del paquete que vengan firmados tienen que tener la firma
  intacta (`WinVerifyTrust`, sin red: sin consultar revocaciones, la cadena solo con la cache). Una firma rota (o de un
  certificado revocado o desautorizado) impide instalar; lo que no se puede validar sin red (la cadena, el sello de
  tiempo...) se acepta con aviso; sin firma se acepta (hoy el motor sale sin firmar: hace falta un certificado de firma
  de codigo, ver Pendiente).
- **Modo de desarrollo** del actualizador, solo explicito (`"dev_allow_unverified": true` en `update.json` o
  `CRAMION_UPDATE_DEV=1`; no se puede activar desde la interfaz): admite `http://` y releases sin SHA-256, para probar un
  feed propio. La pantalla final lo dice («Modo de desarrollo: paquete instalado SIN verificar»).
- **Paquetes de la Store con codigo C++** (`CramionEditor/src/PackageCode.h`): un paquete con `.cpp`, `.h`, `.hpp`,
  `.inl`... **nunca se compila sin permiso**. Antes de copiar nada a `Assets/Packages`, el Package Manager ensena la
  lista de sus archivos de codigo y quien lo publico (la cuenta de la Store, «Nombre (@usuario)», no el `author` del
  manifiesto, que lo escribe cualquiera) y pregunta: *Instalar y permitir el codigo*, *Instalar sin el codigo* (los
  assets se instalan y el codigo queda bloqueado) o *Cancelar*. La casilla **Confiar en este autor** (solo para
  paquetes de la Store) no vuelve a preguntar por los paquetes de esa cuenta en ese servidor
  (`%LOCALAPPDATA%/Cramion/Settings/PackageTrust.json`; la cuenta va con su numero: un nombre borrado y vuelto a
  registrar no hereda la confianza); un `.crwpack` del disco siempre pregunta. El codigo bloqueado lleva la marca
  `.cramion-codigo-bloqueado` en la carpeta del paquete y el compilador de scripts se salta esa carpeta (editor, Play
  y exportar, tambien a Android); la ficha del paquete dice *Codigo C++: N archivo(s), bloqueado* y tiene **Permitir
  el codigo...** (lo desbloquea, pone la fecha de ahora a sus archivos y compila). Si el codigo de un paquete ya
  estaba compilado (permitido, o instalado antes de la 3.0) y se quita el paquete o se reinstala *sin el codigo*, sale
  tambien de la DLL de los scripts (se borra y se compila el resto; con Play o una compilacion en marcha, la
  instalacion espera y *Quitar* no se deja). Lo instalado guarda `codeFiles` en `ProjectSettings/Packages.json` (solo
  los que traen codigo; los de antes no cambian).
- **MCP**: `package_install` instala con el codigo **bloqueado** salvo con `"allow_cpp": true` explicito (para cuando el
  usuario lo pide); `package_state` da `code_files` y `code_blocked` de cada paquete con codigo, y `package_versions` y
  el catalogo de `packages`, `has_code`.
- **Cramion Store** (`web-api`, `docs/store`): cada version lleva `has_code` (la API lo calcula del indice del
  `.crwpack` al subirlo y, al arrancar, para las versiones subidas antes; columna nueva en SQLite y MySQL, se anade sola
  a una base de antes). La web marca esas versiones con **Contiene codigo C++** (lista, ficha y version) y el editor lo
  avisa en la ficha antes de instalar. El editor no se fia de ese dato: decide con los archivos reales del paquete
  descargado.
- **Integridad de los `.crpack`** (`project/Pack.h`): detras del indice va la extension `CRPX` (version 1): el XXH64 de
  cada archivo y de cada bloque de 1 MiB del original, y una suma final que cubre el indice y la propia extension. Al
  descomprimir, **cada bloque se compara en cuanto sale** (un byte cambiado para la extraccion en ese bloque: «Paquete
  danado (Assets/..., bloque 3)»); un indice o unas sumas estropeadas se detectan al abrir el paquete. El formato sigue
  siendo la version 1: un juego de antes lee el paquete nuevo sin ver las sumas, y un paquete de antes (sin ellas) se
  sigue leyendo igual (con el checksum de zstd de cada archivo, como siempre) y da el mismo `packId`.
- **Comprobacion de los assets al arrancar** (`checkPackFolder`, `extractPackFolder`, `repairPackFolder`): junto a lo
  descomprimido queda `.crpack_manifest` (ruta, tamano, fecha y XXH64 de cada archivo, con su propia suma) ademas del
  `.crpack_id` de siempre (que se escribe lo ultimo: una extraccion cortada se repite entera). La comprobacion
  **rapida** (por defecto) recorre la carpeta sin abrir ningun archivo y compara tamano y fecha; la **completa** ademas
  calcula el XXH64 de cada uno (lee todo). Lo que falte o haya cambiado **se vuelve a sacar del paquete, solo eso**; una
  carpeta sin manifiesto (descomprimida por una version de antes) se descomprime entera una vez. Si no se puede reparar,
  el juego avisa en el registro y arranca con lo que hay (como antes). En la configuracion de compilacion: **Comprobar
  los assets** (*No*, *Rapida*, *Completa*), que va a `game.ini` como `verify_assets=none|full` (la rapida no escribe
  linea). El servidor dedicado hace lo mismo con su carpeta.
- **Android: `allowBackup`** (configuracion de compilacion > Android > Permisos: *Copia de seguridad de los datos*):
  apagado por defecto (`android:allowBackup="false"`): nadie con el movil y un cable puede sacar o cambiar las
  partidas y los ajustes con `adb backup` (hasta Android 11; desde Android 12 ya no los copia). Encendido, Android
  tambien los guarda en la cuenta de Google. Antes de la 3.0 iba siempre encendido.
- Pruebas: `CramionUpdateTests` (vectores del RFC 8032, firma y comprobacion por trozos, firma de otra clave, `.sig`
  roto, `require_signature`, modo de desarrollo, http rechazado, Authenticode con el `cmake.exe` firmado de Kitware y
  una copia estropeada, la clave publica de las releases), `CramionPackageCodeTests` (nueva: que es codigo, autores de
  confianza, la decision y la carpeta bloqueada fuera de la compilacion), `CramionPackTests` (XXH64 contra la referencia
  y contra el checksum de zstd, sumas, bloque cambiado, indice y extension estropeados, paquete de antes, manifiesto,
  rapida/completa y reparacion), `CramionBuildConfigTests` (`verify_assets`, `allow_backup`), `CramionAndroidBuildTests`
  (`allowBackup` en el manifiesto) y `web-api/test_api.py` (`has_code`).

## Archivos tocados

Nuevos:
- `CramionUpdater/include/CramionUpdater/Signature.h`, `CramionUpdater/src/Signature.cpp`: Ed25519 (Monocypher),
  `Ed25519Verifier` por trozos, claves de las releases (`kReleaseKeys`), hexadecimal, archivo de la clave, Authenticode
  (`WinVerifyTrust`).
- `CramionUpdater/tools/FirmaMain.cpp`: `crfirma`.
- `cmake/FirmaRelease.cmake`: `cramion_sign_release(<archivo>)`.
- `CramionEditor/src/PackageCode.h`, `PackageCode.cpp`: codigo C++ de los paquetes (sin ImGui).
- `CramionEditor/tests/PackageCodeTests.cpp`: `CramionPackageCodeTests`.
- `NOTAS-V3-seguridad.md` (este archivo).

Modificados (bloques localizados; lo nuevo al final de cada struct/lista):
- `CramionUpdater/CMakeLists.txt`: Monocypher 4.0.2 (FetchContent con SHA-256, `cramion_monocypher`), `Signature.cpp`,
  `wintrust`/`crypt32`, objetivo `crfirma`, `CRAMION_SIGNED_SAMPLE` para la prueba.
- `CramionUpdater/include/CramionUpdater/Update.h`, `src/Update.cpp`: `Release::signature`/`sig_url` (lee el `.sig` de
  GitHub o el campo del feed), `PackageCheck` y `verifyPackage` nuevo (el de `bool*` sigue), `secureUrl`,
  `developerMode`, `downloadPackage`, `checkPackageAuthenticode`, `Settings::require_signature` y
  `dev_allow_unverified` (en `update.json` solo si estan encendidos), `fetchLatest` solo por HTTPS.
- `CramionUpdater/src/UpdaterMain.cpp`: descarga con `downloadPackage`, `verifyPackage` con firma, Authenticode tras
  descomprimir y lo comprobado en la pantalla final.
- `CramionUpdater/tests/UpdateTests.cpp`: firma, http, modo de desarrollo, Authenticode, clave de las releases.
- `CMakeLists.txt` (compartido): `CRAMION_SIGN_KEY` y `CRFIRMA` al empaquetar; `cramion_package` depende de `crfirma`.
- `cmake/PackageRelease.cmake`, `cmake/PackageReleaseLinux.cmake`: firman el paquete (FirmaRelease.cmake).
- `cmake/CramionTests.cmake`: `CramionPackageCodeTests` (etiquetas `rapidos editor`).
- `THIRD_PARTY_NOTICES.md`: Monocypher (tabla y licencia BSD-2-Clause).
- `CramionCore/include/CramionCore/scripting/CppScripts.h`, `src/scripting/CppScripts.cpp`: `kCppBlockedMarker`; la
  busqueda de fuentes se salta las carpetas con la marca.
- `CramionCore/include/CramionCore/project/Pack.h`, `src/project/Pack.cpp`: `PackEntry::hash_block`/`hash`/
  `block_hashes`, `xxh64`, `Xxh64`, extension `CRPX` (escribir, leer, comprobar por bloque), `packId` con la suma (solo
  en paquetes con sumas), `PackCheck`, `packCheckFromText`, `PackFolderCheck`, `checkPackFolder`, `extractPackFolder`,
  `repairPackFolder` y el manifiesto `.crpack_manifest`.
- `CramionCore/tests/PackTests.cpp`: integridad (y la prueba de tamanos enormes quita antes la extension).
- `CramionEditor/player/PlayerMain.cpp` (compartido): la comprobacion de la carpeta del juego (id + manifiesto) y la
  reparacion; si no se puede reparar, avisa y sigue.
- `CramionEditor/server/ServerMain.cpp`: lo mismo para la carpeta del servidor dedicado.
- `CramionEditor/src/BuildConfig.h`, `BuildConfig.cpp`: `BuildConfig::verify_assets` (1 por defecto) y
  `AndroidBuildSettings::allow_backup` (false), guardado y `game.ini`.
- `CramionEditor/src/EditorBuildConfigs.cpp`: fila *Comprobar los assets*.
- `CramionEditor/src/AndroidBuild.h`, `AndroidBuild.cpp`, `EditorAndroidBuild.cpp`, `EditorExport.cpp`:
  `allow_backup` hasta el manifiesto.
- `CramionEditor/src/EditorPackageManager.cpp`: `has_code` y el autor de la Store, la ventana del codigo C++, *Permitir
  el codigo...*, `codeFiles` en `Packages.json`, MCP `allow_cpp`/`code_files`/`code_blocked`.
- `CramionEditor/src/EditorApp.h` (compartido): `packageInstall(..., int code_policy = 0)`.
- `CramionEditor/src/EditorMcp.cpp`: descripcion de `package_install` (`allow_cpp`) y `package_state`.
- `CramionEditor/CMakeLists.txt`: `CramionPackageCodeTests`.
- `CramionEditor/tests/BuildConfigTests.cpp`, `AndroidBuildTests.cpp`: `verify_assets`, `allow_backup`.
- `web-api/cramion_api.py`, `web-api/test_api.py`: `has_code` (indice del `.crwpack`, columna nueva, relleno al
  arrancar), pruebas.
- `docs/store/store.js` (`codeBadge`), `index.html`, `paquete.html` (la marca) y `admin.html`, `cuenta.html`,
  `panel.html` (`store.js?v=3`).
- Manual: `docs-src/pages/actualizaciones.html` (#firma, #publicar, `require_signature`, HTTPS, Authenticode, modo de
  desarrollo), `paquetes.html` (#codigo, MCP `allow_cpp`), `exportar.html` (#integridad, *Comprobar los assets*,
  *Copia de seguridad (allowBackup)*). `pages.json` sin cambios; `docs/manual` sin regenerar.

## Ajustes, CVars y variables de entorno

No hay CVars nuevas en el registro del motor (el actualizador es una aplicacion aparte y no carga las CVars).
- `update.json` (`%LOCALAPPDATA%/Cramion/update.json`, el de los ajustes del actualizador):
  - `"require_signature": true` (= **update.RequireSignature**): solo releases con firma Ed25519 valida. Por defecto
    apagado (en la transicion vale el SHA-256).
  - `"dev_allow_unverified": true`: modo de desarrollo (http:// y releases sin SHA-256). Por defecto apagado.
  - Solo se escriben si estan encendidos: un `update.json` de antes queda igual.
- `CRAMION_UPDATE_DEV=1` (entorno): el mismo modo de desarrollo, para una sesion.
- `CRAMION_SIGN_KEY` (`-D` al configurar o entorno): la clave privada con la que `cramion_package` firma el paquete.
- `game.ini`: `verify_assets=none|quick|full` (sin linea = `quick`). `BuildConfigs.json`: `verify_assets` (0, 1, 2;
  1 por defecto) y `android.allow_backup` (false por defecto).
- `%LOCALAPPDATA%/Cramion/Settings/PackageTrust.json`: `{"authors": ["<servidor>#<usuario>#<id>", ...]}` (sin `#<id>`
  si el servidor no da el numero de la cuenta; ver Revision).
- `Assets/Packages/<paquete>/.cramion-codigo-bloqueado`: la marca del codigo bloqueado (texto con la lista de archivos).

## API

- C++ (`CramionUpdater`): ver `Signature.h` (`ed25519PublicKey`, `ed25519Sign`, `ed25519Verify`, `Ed25519Verifier`,
  `ed25519VerifyFile`, `ed25519RandomSeed`, `releasePublicKeys`, `setReleasePublicKeysForTesting`,
  `verifyReleaseSignatureFile`, `toHex`, `fromHex`, `parseSignatureText`, `signatureText`, `parsePublicKeyText`,
  `readSeedFile`, `writeSeedFile`, `wipe`, `checkAuthenticode`, `authenticodeStatusName`) y `Update.h` (`PackageCheck`,
  `verifyPackage(release, zip, PackageCheck&, error)`, `secureUrl`, `developerMode`, `downloadPackage`,
  `checkPackageAuthenticode`).
- C++ (`CramionCore`, `project/Pack.h`): `xxh64`, `Xxh64`, `PackCheck`, `packCheckFromText`, `PackFolderCheck`,
  `checkPackFolder`, `extractPackFolder`, `repairPackFolder`; `PackEntry::hash_block`, `hash`, `block_hashes`.
  `scripting::kCppBlockedMarker` en `CppScripts.h`.
- Editor: `packagecode::` (`isCodeFile`, `codeFilesIn`, `trustKey`, `loadTrust`, `saveTrust`, `decide`, `isBlocked`,
  `setBlocked`, `touch`).
- MCP: `package_install` + `allow_cpp`; `package_state`/`packages` + `code_files`, `code_blocked`.
- Web API: `has_code` (true/false/null) en cada version (`/packages/<nombre>`, la lista de versiones).
- Scripts (Lua, C++ de juego, Visual Scripts): sin cambios; el SDK (`Api.gen.h`) no se toca.

## Pruebas y resultados

Compilado en `build-rm` (Windows, clang + lld, Ninja) con `v3-tanda/compila.sh`: `crfirma`, `CramionUpdater`,
`CramionUpdateTests`, `CramionPackageCodeTests`, `CramionBuildConfigTests`, `CramionAndroidBuildTests`,
`CramionPackTests`, `CramionEditor`, `CramionPlayer` y `CramionServer`: sin errores y sin avisos nuevos en lo tocado
(Monocypher va con `-w`). Pruebas una a una con `v3-tanda/bajo.sh ctest -R ...`:

| Prueba | Etiquetas | Resultado |
|---|---|---|
| `CramionUpdateTests` | (sin etiqueta) | OK, 138 comprobaciones, TODO OK (3,1 s) |
| `CramionPackageCodeTests` (nueva) | rapidos, editor | OK, 25 comprobaciones, TODO OK (0,2 s) |
| `CramionPackTests` | (sin etiqueta) | OK, 0 fallos (6,2 s) |
| `CramionBuildConfigTests` | rapidos, editor | OK, TODO OK (1,1 s) |
| `CramionAndroidBuildTests` | lentos, editor | OK, 58 comprobaciones, 0 fallos, APK real (25,5 s) |
| `web-api/test_api.py` | (Python, servidor local en 127.0.0.1) | OK, todas las pruebas de la API |

Ademas, con el `crfirma.exe` compilado y la clave de verdad (fuera del repositorio): `crfirma publica` da
`8c8adaf3...8ce9484b` (la misma que calculo la referencia en Python del RFC 8032 con la que se creo la clave y la que
lleva `kReleaseKeys`); `firmar` + `verificar` de un archivo de 3 MB vale con las claves del motor, con un byte cambiado
dice NO VALE, con `--clave` de otra clave dice NO VALE, y la firma del mensaje de prueba sale identica a la de
`CramionUpdateTests` (Ed25519 es determinista). `cmake/FirmaRelease.cmake` probado con `cmake -P` sobre un zip de
prueba: con `-DCRAMION_SIGN_KEY` (la clave de verdad) y con la variable de entorno deja el `.sig` y lo comprueba; sin
clave avisa y borra un `.sig` viejo; con otra clave para con un error y no deja `.sig`.

No ejecutadas (y por que): `CramionCppScriptTests` y `CramionTemplateTests` (lentas: compilan scripts de C++ de verdad y
juegan las plantillas; el cambio en la busqueda de fuentes es solo saltarse las carpetas con la marca y lo prueba
`CramionPackageCodeTests` con el `CppScriptSystem` real); nada con ventana ni GPU.

## Pendiente (y por que)

- **Sistema de archivos virtual (leer del `.crpack` sin descomprimir)**: no es viable en este bloque. El motor abre los
  assets por ruta en ~105 sitios (`std::ifstream` en 69 archivos) y ademas stb_image, assimp, ufbx y miniaudio cargan
  por ruta. Plan: (1) una capa `io::open(ruta)` (lector con `read`/`seek`/`size`) que mire primero un `.crpack` montado
  y luego el disco; (2) pasar los cargadores a esa capa empezando por los que mas pesan (texturas, `.crdata`, audio en
  streaming), con las librerias por memoria o por callbacks (stb y miniaudio los tienen; assimp con `IOSystem`; ufbx con
  `ufbx_stream`); (3) en el `.crpack`, cada archivo grande en frames de zstd independientes por bloque (1 MiB) con su
  posicion comprimida en la extension: lectura aleatoria sin descomprimir desde el principio; (4) las sumas `CRPX` por
  bloque de este bloque ya permiten comprobar cada bloque leido bajo demanda. Mientras tanto, la carpeta descomprimida
  se comprueba con el manifiesto.
- **Firmar con Authenticode los `.exe` del motor**: hace falta un certificado de firma de codigo (de pago, o Azure
  Trusted Signing). El actualizador ya comprueba los que vengan firmados; cuando haya certificado, se firma en
  `PackageRelease.cmake` con `signtool` antes de comprimir.
- **Publicar el `.sig` en cada release** (subirlo con el zip y el `.sha256`) y, cuando todas las versiones en uso lo
  traigan, encender `require_signature` por defecto en una version posterior.
- **`cramion_package` entero no se ha ejecutado** (empaqueta el motor completo, con las ABIs de Android): la firma del
  zip se probo con `FirmaRelease.cmake` por separado (ver Pruebas). Tampoco se ha compilado en Linux (el `.tar.gz` se
  firma igual; `crfirma` usa `getrandom`).
- **Quitar autores de confianza desde la interfaz**: hoy se borra su linea de `PackageTrust.json` (el manual lo dice).
- **Bloquear otra vez el codigo** de un paquete ya permitido desde la ficha: hoy, *Reinstalar* y elegir *Instalar sin
  el codigo* (si su autor es de confianza, antes hay que quitar su linea de `PackageTrust.json`), o quitarlo y volver
  a instalarlo sin el codigo; en los dos casos su codigo sale tambien de la DLL de los scripts.
- **Nada probado en el editor ni con GPU** (prohibido abrir ventanas en esta tanda): la ventana del codigo C++, la fila
  *Comprobar los assets*, la casilla de `allowBackup` y la pantalla final del actualizador estan compiladas pero sin
  ver.

## Riesgos

- **`allowBackup` apagado por defecto**: un juego exportado con la 3.0 ya no guarda sus partidas en la copia de Google;
  quien cambie de movil las pierde salvo que el juego tenga su nube (o se encienda la opcion). Es lo que pide el
  ROADMAP; esta en el manual y en el aviso de la casilla.
- **Comprobacion rapida al arrancar (por defecto)**: un juego que escribiera *a proposito* sobre sus propios assets
  descomprimidos (no deberia: `Save`/`Prefs` van a otra carpeta) veria esos archivos vueltos a sacar del paquete. Para
  eso, `verify_assets=none`. Coste: recorrer la carpeta (sin abrir archivos) en cada arranque; con miles de archivos,
  unos milisegundos.
- **Fechas en FAT32/exFAT**: guardan la hora local; tras un cambio de horario de verano, todas las fechas se ven movidas
  una hora y la rapida reextrae el juego entero una vez (luego el manifiesto queda al dia). En NTFS y en Android no.
- La rapida no ve un cambio que conserve tamano y fecha (hay que poner la fecha a mano): para eso esta la completa.
- **Clave de las releases**: si se pierde la privada, las versiones ya instaladas solo aceptaran releases sin firma
  (mientras `require_signature` siga apagado) o firmadas con una clave que ya conozcan; hay que guardar una copia
  cifrada fuera del PC. Si se filtra, hay que publicar una version con otra clave y quitar la vieja de `kReleaseKeys`.
  Mientras `require_signature` este apagado, un atacante que controle la release puede quitar la firma y el `.sha256`
  sigue siendo lo que protege (el mismo nivel que antes): la firma protege de verdad cuando se encienda.
- **Releases sin SHA-256**: un feed propio (CRAMION_UPDATE_FEED) que no lo publique ya no instala; hay que publicarlo o
  usar el modo de desarrollo.
- `PackageTrust.json` va por usuario (no por proyecto): confiar en un autor vale para todos los proyectos de ese PC.
- La marca de bloqueo es un archivo: quien pueda escribir en `Assets/Packages` puede quitarla (no es una frontera
  contra el propio usuario, sino contra instalar y compilar sin querer).
- Monocypher se compila con `-O2 -w` aparte (sin los avisos del proyecto).

## Que probar a mano (editor y GPU)

1. **Package Manager**: instalar desde la Store (servidor de pruebas) un paquete con `.cpp`: la ventana lista sus
   archivos y el autor; *Instalar sin el codigo* (la ficha dice *bloqueado*, los scripts del paquete no aparecen en la
   compilacion), luego *Permitir el codigo...* (compila con ellos). Repetir con *Confiar en este autor* y comprobar que
   el siguiente paquete de esa cuenta no pregunta. Un `.crwpack` del disco con codigo siempre pregunta. *Cancelar* no
   toca `Assets`.
2. **MCP**: `package_install` sin `allow_cpp` deja `code_blocked: true` en `package_state`; con `allow_cpp: true`, se
   compila.
3. **Exportar** un juego con *Comprobar los assets* en *Rapida*: abrirlo, borrar o cambiar un archivo de
   `%LOCALAPPDATA%/Cramion/Games/<juego>/Assets` y volver a abrirlo: el registro dice «Assets que faltan o cambiaron:
   N» y el juego arranca bien. Con *Completa*, cambiar un byte sin cambiar la fecha. Un juego exportado con la 2.x
   (carpeta sin manifiesto) se descomprime entero una vez.
4. **Android**: exportar con y sin *Copia de seguridad de los datos* y mirar `allowBackup` en el manifiesto del APK
   (`aapt dump xmltree`); `adb backup` sin ella no saca datos.
5. **Actualizador**: con un feed de pruebas por `file:///` (zip + `.sha256` + `.sig` firmado con una clave de prueba y
   esa clave anadida a mano), la pantalla final dice «Paquete verificado con SHA-256 y firma Ed25519.»; con un `.sig`
   de otro zip, no instala. Un feed por `http://` da error salvo con `CRAMION_UPDATE_DEV=1`.
6. **Empaquetar**: `cmake -DCRAMION_SIGN_KEY=D:/Trabajo/NewProyects/claves/cramion-release-ed25519.key` y
   `cmake --build build --target cramion_package`: sale `Cramion-win64.zip.sig` y `crfirma verificar
   Cramion-win64.zip` dice que vale. Comprobar que el zip **no** lleva la clave.
7. **Otro proyecto a media instalacion** (de la revision): con la pregunta del codigo C++ abierta, o con un paquete aun
   descargandose, abrir otro proyecto (por MCP, `open_project`): la ventana se cierra, no se instala nada en el nuevo
   (aviso «Se abrio otro proyecto...») y su `ProjectSettings/Packages.json` no cambia.
8. **Codigo ya compilado que se bloquea o se quita** (de la revision): un paquete con `.cpp` permitido y compilado, con
   uno de sus scripts en la escena; *Reinstalar* > *Instalar sin el codigo*: se borra la DLL de `Library/CppScripts`,
   se compilan los scripts del proyecto y en Play el del paquete sale como script que falta. Con Play en marcha, la
   instalacion espera a que acabe («Esperando a que acaben Play y la compilacion...»). Lo mismo con *Quitar* (en Play
   no se deja).

## Clave de las releases (operativa)

- Privada: `D:/Trabajo/NewProyects/claves/cramion-release-ed25519.key` (fuera del repositorio; permiso solo para el
  usuario). **No se sube ni se copia al zip.** Conviene una copia cifrada fuera de este PC.
- Publica (en `CramionUpdater/src/Signature.cpp`, `kReleaseKeys`):
  `8c8adaf312b020e21ade46cb73e596c66ea22ba1020a2db5fbbaa6d98ce9484b`.
- Firmar a mano: `crfirma firmar <clave.key> Cramion-win64.zip` (deja `Cramion-win64.zip.sig`); comprobar:
  `crfirma verificar Cramion-win64.zip`.
- Cambiar de clave: `crfirma claves <nueva.key>`, anadir su publica **detras** de la actual en `kReleaseKeys`, publicar
  una version firmada con la vieja que ya conozca la nueva, y despues firmar con la nueva (la vieja se puede quitar de
  `kReleaseKeys` cuando ya no se firme con ella; si se filtro, en la primera version que se pueda).

## Revision

Revision independiente de `git diff main...v3-seguridad` entero (actualizador, `crfirma`, `FirmaRelease.cmake`,
`.crpack` con `CRPX` y manifiesto, `PlayerMain`/`ServerMain`, `PackageCode` + Package Manager + MCP, `web-api`,
Android, manual). La empezo un revisor que se corto por el limite de uso el 04/12 (arreglos 1 a 8, que quedaron sin
commit) y la termino otro el 06/12: repaso esos arreglos, los compilo y probo, los subio en «Revision v3-seguridad (1)»
y anadio los arreglos 9 a 16 en «Revision v3-seguridad (2)».

**Comprobado y bien** (sin cambios):
- Ed25519: la verificacion por partes (SHA-512(R||A||M) + `crypto_eddsa_reduce` + `crypto_eddsa_check_equation`) es
  la misma cuenta que `crypto_ed25519_check`; vectores del RFC 8032; Monocypher fijado por SHA-256 y con su aviso en
  `THIRD_PARTY_NOTICES.md`. `verifyReleaseSignatureFile` salta las claves a cero.
- Retrocompatibilidad: el `.crpack` sigue en formato 1 (`CRPX` va detras del indice y un lector viejo lo ignora); el id
  de un paquete viejo no cambia; una carpeta descomprimida por la 2.x (sin manifiesto) se descomprime entera una vez y
  el juego no reescribe sus assets (la rapida no entra en bucle); un `update.json`, un `game.ini` o un
  `BuildConfigs.json` de antes quedan con los valores por defecto. Escenas, prefabs, `.crdata`, mundos y juegos como
  Horizonz no se tocan.
- La marca de bloqueo se escribe antes de copiar los `.cpp` e `importFolder` no la pisa (nunca sobrescribe ni borra:
  un paquete que traiga su propia `.cramion-codigo-bloqueado` no la quita) y viaja en la exportacion (el servidor de
  Linux tampoco compila ese codigo). El indice del `.crwpack` que lee `cramion_api.py` coincide con `CrwPack.cpp`, y
  las listas de extensiones de codigo de la API y del editor son las mismas 14.
- Clave privada: busqueda de la semilla (hex en minusculas y mayusculas y los 32 bytes en binario; sin imprimirla) en
  este worktree, `v3-tanda`, `claves` y la carpeta temporal de los agentes, y en los 13 308 objetos del repositorio
  (tambien los no alcanzables; 13 873 al repetirla al terminar, ver Pruebas de la revision): **0 coincidencias**. El
  `.key` tiene permiso solo para su propietario y `build-rm` no tiene `CRAMION_SIGN_KEY` ni zips.
- El informe del implementador (`v3-seguridad-impl.json`) se cumple en lo que se pudo comprobar: compila, sus pruebas
  pasan, `crfirma` no va en el zip (`PackageRelease.cmake` copia una lista fija de `.exe`), la firma del zip se
  comprueba con las claves del actualizador antes de darla por buena, las pruebas solo anaden comprobaciones (la unica
  quitada, «sin SHA-256 publicado: se instala», es justo lo que cambia) y no se afloja ningun umbral. Lo que no era del
  todo cierto: «una firma rota impide instalar» tambien bloqueaba lo que solo no se puede validar sin red (1), y «el
  compilador de scripts se salta esa carpeta» no valia para una marca con forma de carpeta (9) ni para el codigo ya
  compilado (12).

**Problemas encontrados y arreglados:**
1. **Authenticode bloqueaba actualizaciones sin motivo**: cualquier codigo de `WinVerifyTrust` no previsto
   (`TRUST_E_TIME_STAMP`, `CERT_E_WRONG_USAGE`...) y una firma «que no se puede leer» (`TRUST_E_NOSIGNATURE` con otro
   `GetLastError`, que tambien sale si un antivirus tiene el archivo abierto) daban `Invalid` = no se instala. El
   paquete del motor ya trae `.dll` de terceros firmados (NVIDIA, AMD, LunarG, Microsoft): bastaba un PC sin la cadena
   o con un sello de tiempo que no valida sin red para quedarse sin actualizar, cuando quitar la firma daria lo mismo
   (sin firma se acepta) y el zip ya se comprobo con su SHA-256 (y su firma Ed25519). Ahora solo bloquea lo que
   demuestra un archivo cambiado o un firmante desautorizado (`TRUST_E_BAD_DIGEST`, `TRUST_E_EXPLICIT_DISTRUST`,
   `TRUST_E_CERT_SIGNATURE` y `CERT_E_REVOKED`, que faltaba); lo demas es `Untrusted` (aviso con el codigo). La
   decision va en `classifyAuthenticode` (`Signature.h`) y se prueba codigo a codigo.
2. **Coste sin usar en el editor**: `sourcesIn` (la busqueda de `.cpp`, cada 2 s con el editor abierto) hacia un
   `exists(<carpeta>/.cramion-codigo-bloqueado)` por cada carpeta de `Assets`, hubiera paquetes o no. Ahora la marca se
   ve en la propia enumeracion (ninguna llamada de mas) y su carpeta se filtra al final, comparando por carpetas.
3. **Android, comprobacion rapida en cada arranque**: `scanFolder` pedia `file_size` y `last_write_time` al
   `directory_entry`; libc++ no los guarda al enumerar y hacia dos `stat` por archivo. Ahora `refresh()` una vez (un
   `stat`) solo con libc++; con la STL de MSVC ya venian de la enumeracion.
4. **Ventana del codigo C++ al cambiar de proyecto**: si se abria otro proyecto (por ejemplo por MCP) con la pregunta
   pendiente, *Instalar* copiaba en el proyecto nuevo un paquete resuelto (y en la cache) del anterior, y `busy` se
   quedaba puesto. `syncProject` ahora la descarta (tambien la de *Permitir el codigo...*) y las ventanas se cierran.
5. **Autores de confianza por nombre**: la clave era `<servidor>#<usuario>`; el superadmin puede borrar cuentas y el
   nombre se puede volver a registrar, heredando la confianza. Ahora `<servidor>#<usuario>#<id>` (la API ya devolvia
   el id del autor); con un servidor que no lo de, como antes.
6. **Rutas de red en el actualizador**: `\\servidor\carpeta` (o `file:///%5C%5Cservidor...`) pasaba por «archivo
   local»: iria por SMB, sin HTTPS, y Windows mandaria las credenciales del usuario a ese servidor. Ahora solo en el
   modo de desarrollo.
7. **Manual y textos**: `allowBackup` (con targetSdk 35, `adb backup` solo importa hasta Android 11; en Android 12 o
   mas nuevo algunos moviles copian los datos en la transferencia directa aunque este apagado), que bloquea Authenticode
   y que no, las rutas de red, `allow_cpp` en `mcp.html` y el aviso de la casilla de Android.
8. Limpieza: `verified_` del actualizador ya no se leia (lo sustituyo `check_summary_`).
9. **Marca de bloqueo con forma de carpeta**: `sourcesIn` miraba antes si era una carpeta oculta (nombre con punto)
   que si era la marca, asi que una `.cramion-codigo-bloqueado` que fuera carpeta no bloqueaba nada mientras
   `isBlocked` (que solo mira si existe) decia «bloqueado». Ahora la marca se mira primero, sea archivo o carpeta, y
   solo en los nombres que empiezan por punto (los demas archivos no pagan ninguna copia de mas); prueba nueva en
   `CramionPackageCodeTests`.
10. **Nombre y version de la Store en rutas** (de antes de la 3.0; se arregla aqui porque se saltaba la pregunta del
    codigo): el instalador metia la version que devuelve el servidor (y el nombre elegido en su catalogo) en rutas de
    `Library/PackageCache` y `Assets/Packages` sin validarlos. Con `../` un servidor malo (otro registro o uno
    comprometido) podia borrar y escribir fuera de la cache, por ejemplo descomprimir `.cpp` en `Assets/Scripts`, que
    se compilan solos. Ahora `validName`/`validVersion` (las mismas reglas que la API al subir) antes de usarlos.
11. **Instalar en otro proyecto** (tambien de antes; el punto 4 solo cubria la pregunta pendiente): una instalacion
    que se descargaba (o esperaba a las importaciones) al abrir otro proyecto se aplicaba en el nuevo con lo preparado
    en la cache del anterior y, si su accion corria antes que `syncProject`, guardaba la lista de paquetes del anterior
    en el `Packages.json` del nuevo. Ahora, si lo preparado no esta en la cache del proyecto abierto (`stagedFor`), no
    se instala y se avisa.
12. **Codigo ya compilado que se bloquea o se quita**: reinstalar o actualizar con *Instalar sin el codigo* (o por MCP
    sin `allow_cpp`) un paquete cuyo codigo estaba permitido, o instalado antes de la 3.0, dejaba ese codigo en la DLL
    de los scripts; quitarlo, igual. `upToDate()` solo compara fechas y no ve fuentes que desaparecen, asi que seguia
    ejecutandose en Play y se exportaba. Ahora se borra la DLL de `Library/CppScripts` (`dropCompiledScripts`) y se
    fuerza la mirada (con mas codigo C++ en el proyecto, se compila ya sin el); con Play o una compilacion en marcha la
    instalacion espera a que acaben y *Quitar* no se deja (lo dice).
13. **Quien lo publico, con su usuario**: la ventana del codigo C++ ensenaba solo el nombre visible de la cuenta, que
    cada uno elige (otro puede llamarse igual que un autor conocido) y con el que se marca *Confiar en...*. Ahora
    «Nombre (@usuario)».
14. **Rutas de red con prefijo**: `\\?\GLOBALROOT\Device\Mup\servidor\...` y `\\.\UNC\...` pasaban por locales; con
    prefijo ahora solo vale una unidad (`\\?\C:\...`). Pruebas nuevas en `CramionUpdateTests`.
15. **MCP**: `package_versions` y el catalogo de `packages` dan `has_code` (para saber antes de instalar que hara falta
    `allow_cpp`); la descripcion de la herramienta lo dice.
16. **Textos**: `adb backup` importa hasta Android 11 (el minimo de los juegos es Android 8), no solo en 10 y 11
    (casilla, `exportar.html` y aqui); el comentario de `scanFolder` sobre libstdc++; el manual de paquetes explica los
    paquetes de antes de la 3.0, el codigo ya compilado y el @usuario; la entrada del CHANGELOG de arriba, *Pendiente*
    y *Que probar a mano* (7 y 8, nuevos), al dia con todo esto.

**Pruebas de la revision:**
- Compilado en `build-rm` con `v3-tanda/compila.sh`, sin errores: primero `CramionUpdateTests`, `crfirma`,
  `CramionUpdater`, `CramionPackageCodeTests` y `CramionPackTests` con los arreglos 1 a 8; al final, con todo,
  `CramionUpdateTests`, `CramionUpdater`, `crfirma`, `CramionPackageCodeTests`, `CramionPackTests`, `CramionEditor`,
  `CramionPlayer` y `CramionServer` (el editor entero: no se habia compilado con los cambios de cabeceras de 1 a 8).
  Ningun aviso nuevo: los que salen (`getenv` en `CppScripts.cpp` y `EditorMcp.cpp`, `localtime`,
  `missing-field-initializers` en otros archivos del editor) son de antes.
- Pruebas una a una con `v3-tanda/bajo.sh ctest -R ...`:

| Prueba | Resultado |
|---|---|
| `CramionUpdateTests` | OK, 148 comprobaciones, TODO OK (5,1 s): ademas de las de antes, Authenticode codigo a codigo (1), rutas de red (6) y con prefijo (14) |
| `CramionPackageCodeTests` | OK, 29 comprobaciones, TODO OK (2,1 s): autores por id (5), otro paquete con el mismo principio de nombre (2) y la marca como carpeta (9) |
| `CramionPackTests` | OK, 0 fallos (2,1 s), con «mismo tamano y otra fecha» (3) |
| `web-api/test_api.py` | OK, todas las pruebas de la API (servidor local en 127.0.0.1) |

- `crfirma publica` con la clave de verdad sigue dando `8c8adaf3...8ce9484b` (sin imprimir la privada).
- Clave privada, repetida al terminar (con los commits de la revision): 13 873 objetos de git (tambien los no
  alcanzables), 1 607 archivos del worktree (sin `build-rm`) y los 81 de `v3-tanda`: **0 coincidencias** de la semilla
  (hex en minusculas y mayusculas y los 32 bytes). El `.key` sigue solo con permiso para su propietario; `build-rm` no
  tiene zips ni `CRAMION_SIGN_KEY`.
- No ejecutadas: `CramionCppScriptTests` y `CramionTemplateTests` (lentas; el cambio de `sourcesIn` solo toca los
  nombres que empiezan por punto y lo prueba `CramionPackageCodeTests` con el `CppScriptSystem` real),
  `CramionBuildConfigTests` y `CramionAndroidBuildTests` (la revision no toca su codigo), y nada con ventana ni GPU: lo
  nuevo del Package Manager (11, 12 y 13) esta compilado pero sin ver (*Que probar a mano*, 7 y 8).

**Riesgos que quedan** (no arreglados, y por que):
- **Vuelta a una version vieja**: la firma cubre los bytes del zip, no su version. Quien controle la release (o el feed)
  puede servir un zip viejo bien firmado como si fuera nuevo, y con `require_signature` encendido seguiria valiendo.
  Arreglo para una version posterior (cambia lo que se publica): firmar tambien la version (por ejemplo un `.sig` sobre
  «version + SHA-256») o comprobar que el paquete trae la version anunciada.
- **Id reutilizado en SQLite**: `users.id` es `INTEGER PRIMARY KEY` sin `AUTOINCREMENT`; si se borra la ultima cuenta,
  la siguiente puede recibir su id (y, con el mismo nombre, la confianza). Tiene que ser justo el siguiente registro;
  en MySQL (`AUTO_INCREMENT`) no pasa.
- **Transferencia directa en Android 12+**: `allowBackup=false` no la impide en todos los moviles; seria con
  `dataExtractionRules` (un XML en `res/xml`) y aun asi algunos fabricantes no lo respetan. No sirve para cambiar
  partidas (no es una via para hacer trampas).
- `crfirma claves` crea el `.key` con el permiso heredado de la carpeta y lo restringe justo despues (una ventana de
  microsegundos). La clave de verdad ya tiene el permiso bien.
- **Borrar a mano un `.cpp`** (o la carpeta de un paquete fuera del Package Manager) deja su codigo en la DLL hasta la
  siguiente compilacion de verdad: `upToDate()` no ve fuentes que desaparecen (de antes de la 3.0; el comentario de
  `EditorProject.cpp`, «si era un .cpp, se compila sin el», no se cumple). El Package Manager ya lo resuelve para sus
  paquetes (12); el arreglo general es del nucleo (guardar la lista de fuentes de la ultima compilacion, compararla en
  `upToDate()` y borrar la DLL cuando no quede ninguna) y no se hizo aqui por tocar `CppScripts.cpp`, que comparten
  otros bloques.
- Sin manifiesto (si `writeManifest` falla: disco lleno, permisos) la carpeta se descomprime entera en cada arranque:
  lento, pero correcto. Un archivo de mas en la carpeta (que el paquete no trae) ni se detecta ni se borra: se
  comprueba lo que trae el paquete.
- Authenticode solo mira los `.exe` y `.dll` de la raiz del paquete (los de `toolchain/` y `android/` no los carga el
  actualizador); el SHA-256 y la firma Ed25519 cubren el zip entero.
- Sigue sin probarse con ventana ni GPU: ver *Que probar a mano* (7 y 8 son de esta revision).
