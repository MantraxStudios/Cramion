# Cramion 3.0 - bloque v3-red (red)

Rama `v3-red` (desde `main` dd0e5ca). Todo lo nuevo esta apagado por defecto: sin tocar nada, por la red va lo mismo
que en 2.8 (protocolo 2) y Horizonz (cliente 3.0 contra su servidor de Node) no cambia.

## Entrada para el CHANGELOG

### Añadido

- **Red: RPC por objeto.** `entity:rpc(nombre, destino, fiable, ...)` en un objeto de red; destino `"Servidor"`,
  `"Dueno"`, `"Todos"`, `"Otros"` o el id de un jugador. Llega a los scripts de ese objeto en los jugadores a los que va:
  C++ `onRpc("Nombre", [](const Value& args, std::uint32_t de) {...})` o `onNetRpc(nombre, args, de)`, Visual Scripting
  evento *On Net RPC* (filtro por nombre; salidas Nombre, Argumentos, De). Siempre pasa por el servidor, que valida quien
  lo pide (por defecto solo el dueño del objeto; `Network.rpcPermission(nombre, "cualquiera"|"servidor"|"dueno")` y el
  campo *RPC públicos* del `NetworkObject` lo abren), su tamaño (`net.RpcMaxBytes`) y cuantos manda cada conexion por
  segundo (`net.RpcRateLimit`, rafagas del doble). Sin partida, el RPC se ejecuta en local (un mismo script para jugar
  solo). Los rechazos salen como aviso en la consola del servidor (uno por segundo de cada RPC y jugador).
- **Red: mensajes no fiables y secuenciados.** `Network.send(nombre, datos, destino, modo)` con modo `"fiable"` (por
  defecto, lo de siempre), `"nofiable"` o `"secuenciado"` (no fiable y solo el mas nuevo de cada nombre y remitente;
  los viejos que llegan tarde se tiran). Canales de ENet aparte (no atascan a los fiables).
- **Red: replicacion por deltas (protocolo 3)**, con `net.Replication 1` o `Network.configure{replication = true}` en
  el servidor y en los clientes: el servidor manda instantaneas con solo lo que cambio respecto al ultimo estado que
  *cada* cliente confirmo (ack con mascara de 32), posicion cuantizada (`net.PositionPrecision`, 1 mm) y giro en
  *smallest three* (`net.RotationBits`, 10 bits), con un presupuesto de bytes por segundo por conexion
  (`net.BandwidthBudget`) repartido por prioridad (distancia al jugador `net.PriorityDistance`, *Prioridad* del
  `NetworkObject` y tiempo esperando) y relevancia (`net.InterestRadius` o la *Relevancia* del objeto). Si cliente y
  servidor no usan el mismo protocolo, la conexion se rechaza con el motivo claro (`onDisconnected`).
- **Red: capacidades.** Un servidor 3.0 anuncia lo que sabe hacer al final del Welcome y el cliente 3.0 contesta
  (Hello); con un servidor o cliente anterior (o el servidor de Node de Horizonz) los mensajes con modo van como
  `sendFast` y los RPC dan un error claro ("el servidor usa una version anterior del motor y no entiende RPC").
- **Red: `Network.configure`, `Network.settings`, `Network.protocol`** y mas contadores en `Network.stats()`
  (`protocol`, `snapshots`, `snapshotBytes`, `snapshotsReceived`, `entriesFull`, `entriesDelta`, `entriesUnchanged`,
  `entriesDeferred`, `entriesOutOfInterest`, `rpcSent`, `rpcReceived`, `rpcRejected`, `rpcRateLimited`,
  `staleDropped`).
- **`NetworkObject`**: campos *Prioridad* (`priority`, 1) y *RPC públicos* (`public_rpcs`, vacio). Los prefabs y
  escenas anteriores se leen igual (valores por defecto).
- **Servidor dedicado: informes de cierre** como los del editor y el juego: excepciones de SEH, `std::terminate`,
  `abort`, virtual pura y parametro no valido en Windows (minidump `.dmp` + informe `.txt` con motivo, pila con
  simbolos, contexto, memoria y las ultimas 120 lineas de la consola); señales en Linux (backtrace + dladdr). En
  `%LOCALAPPDATA%/Cramion/Servers/Crashes` (`~/.local/share/Cramion/Servers/Crashes`). Sin cuadros de error (termina
  para que lo reinicie su servicio) y el siguiente arranque avisa. `--crash-test <n>` para probarlo (0 acceso no
  valido, 1 `abort`, 2 excepcion sin capturar, 3 `std::terminate`).
- **Servidor dedicado**: `--scripts <dll>`, argumentos en UTF-8 (rutas con acentos) y la salida se vacia por lineas
  (se ve al momento con la salida redirigida a un archivo).
- **Editor: Jugar en red** (desplegable de Play, apagado por defecto): Play lanza `CramionServer` y de 1 a 8
  `CramionPlayer` con el proyecto sin exportar y la escena (guardada antes si tenia cambios); los jugadores entran
  cuando el servidor tiene la escena lista, se conectan solos, sus ventanas se reparten en mosaico (en otro monitor si
  lo hay) sin quitar el foco y solo suena el primero. Play otra vez los cierra; al cerrar el editor mueren con el (job
  object). Registro del servidor en `Library/MultiPlay/servidor.log`.
- **CramionPlayer**: opciones de desarrollo `--project`, `--scene`, `--scripts`, `--connect host:puerto`,
  `--window x,y,ancho,alto` (sin activar la ventana), `--instance n` (registro y guardados aparte) y `--mute`. Sin
  ellas, el juego exportado de siempre.

### Compatibilidad

- Protocolo 2 por defecto. Unico cambio en el cable sin activar nada: el Welcome de un servidor 3.0 lleva 4 bytes mas
  al final (las capacidades), que un cliente 2.8 no lee; el cliente 3.0 solo manda su Hello si el Welcome los traia.
  Un cliente 2.8 en un servidor 3.0: el servidor espera su Hello 2 s y luego le manda lo de antes.
- Escenas, prefabs, `.crdata`, scripts y mundos: sin cambios de formato (dos campos nuevos con valor por defecto).
- Fuera de este bloque (documentado en `red.html#prediccion`): prediccion del cliente con reconciliacion y
  compensacion de lag por hueso.

## Archivos tocados

Motor (CramionCore):
- `include/CramionCore/net/Network.h`, `src/net/Network.cpp`: modos de envio, RPC, capacidades, protocolo 3
  (instantaneas, acks, cuantizacion, presupuesto, prioridad, interes), `NetSettings`/`NetStats`, CVars `net.*`.
- `include/CramionCore/net/NetworkObject.h`, `src/net/NetworkObject.cpp`: `priority`, `public_rpcs`.
- `src/scripting/native/NetworkApi.cpp`: `Entity:rpc`, `Network.configure/settings/protocol/rpcPermission`, modo en
  `Network.send`, contadores nuevos, evento `OnNetRpc` a los scripts del objeto, prioridad y RPC publicos al servidor.
- `src/scripting/VisualScript.cpp`, `src/scripting/native/VisualScriptRuntime.cpp`: evento *On Net RPC*.
- `sdk/cramion/Script.h`: `onNetRpc` y `onRpc`. `sdk/cramion/Api.gen.h`, `sdk/cramion/EntityApi.gen.inc`:
  regenerados con `cramion_sdkgen`.
- `tests/NetworkTests.cpp`: 8 grupos de pruebas nuevos. `fuzz/FuzzNet.cpp`: bit de protocolo 3 y semillas de los paquetes nuevos.

Editor, juego y servidor (CramionEditor):
- `server/ServerCrash.h/.cpp` (nuevos), `server/ServerMain.cpp`: informes de cierre, `--scripts`, `--crash-test`,
  argumentos UTF-8, contexto del informe.
- `src/EditorMultiPlay.h/.cpp`, `src/EditorMultiPlayUi.cpp` (nuevos), `src/EditorApp.h` (miembro y dos metodos al
  final), `src/EditorPhysics.cpp` (Play, desplegable, ini).
- `player/PlayerMain.cpp`: opciones de desarrollo (`DevCli`).
- `tests/ServerCrashTests.cpp`, `tests/MultiPlayTests.cpp` (nuevos), `CMakeLists.txt`, `cmake/CramionTests.cmake`.

Manual (docs-src, sin regenerar docs/manual):
- `pages/red.html`: modos de envio, RPC, replicacion por deltas (CVars y contadores), servidor dedicado e informes,
  Jugar en red, diseño de prediccion y compensacion por hueso. `pages/componentes-scripting.html`: campos nuevos del
  `NetworkObject`. `pages.json`: descripcion de la pagina.
- `gen_cpp_api.py`: tabla *CVars de red* en la pagina de CVars. `pages/cpp-network.html`, `cpp-entity.html`,
  `cpp-script.html`, `cpp-cvars.html`: regeneradas con `gen_cpp_api.py`, dejando solo las filas de este bloque. Ojo al
  integrar: en `main` (dd0e5ca) esas paginas ya iban atrasadas respecto al SDK (buses de audio, montages, corrutinas,
  etc. de tandas anteriores); `gen_cpp_api.py` tambien las añade, pero las quite para no mezclar bloques. Conviene
  volver a correr `python docs-src/gen_cpp_api.py` en la rama de integracion.

## CVars (todas `Saved`, en ProjectSettings/CVars.json)

| CVar | Por defecto | Que es |
| --- | --- | --- |
| `net.Replication` | 0 | 1 = replicacion por deltas (protocolo 3); cliente y servidor igual |
| `net.PositionPrecision` | 0.001 | m por paso de la posicion (protocolo 3) |
| `net.RotationBits` | 10 | bits por componente del giro, 6..15 (protocolo 3) |
| `net.SnapshotRate` | 20 | instantaneas por segundo del servidor (protocolo 3) |
| `net.BandwidthBudget` | 64000 | bytes/s de instantaneas por conexion, 0 = sin limite (protocolo 3) |
| `net.InterestRadius` | 0 | m; mas lejos del jugador no se manda, 0 = todo (protocolo 3) |
| `net.PriorityDistance` | 25 | m; a esa distancia un objeto tiene la mitad de prioridad (protocolo 3) |
| `net.RpcRateLimit` | 60 | RPC/s que el servidor acepta de cada conexion (rafaga del doble), 0 = sin limite |
| `net.RpcMaxBytes` | 8192 | tamaño maximo de un RPC |

## API nueva

Scripts (C++ SDK, Visual Scripting):
- `entity().rpc(nombre, destino, fiable, ...)` -> bool.
- `onRpc(nombre, fn(args, de))`, `virtual void onNetRpc(nombre, args, de)`; VS: evento *On Net RPC*.
- `Network::send(nombre, datos, destino, modo)`; `Network::configure(tabla)`, `Network::settings()`,
  `Network::protocol()`, `Network::rpcPermission(nombre[, permiso])`.

Motor (`cramion::net`): `SendMode`, `RpcTarget`, `RpcPermission`, `NetSettings` (+ `fromCVars`), `NetStats`,
`kProtocolDelta`, `kFeatureRpc`, `kFeatureSendModes`; `NetworkSession::configure/settings/protocol/send(..., mode)/
rpc/setRpcPermission/rpcPermission/clearRpcPermissions/setPublicRpcs/setPriority/supports/stats`; para pruebas
`simulateLegacy`, `setHelloTimeout`, `overrideProtocol`; `NetEvent::Type::Rpc` y `Warning`; utilidades
`quantizeCoord/dequantizeCoord/packRotation/unpackRotation/putVarint/getVarint/zigzag/unzigzag/rpcTargetName`.

Editor: `cramion::editor::MultiPlay` (+ `tileWindows`, `multiPlayServerArgs`, `multiPlayClientArgs`,
`quoteCommandLine`, `serverLogReady`, `multiPlayTileArea`). Servidor: `cramion::server::installServerCrashHandler`,
`setServerCrashContext`, `takePendingServerCrash`, `serverTestCrash`.

## Commits (rama v3-red)

- `af6c29b` Red 3.0: RPC por objeto, mensajes no fiables/secuenciados y replicacion por deltas (CramionCore, SDK, pruebas).
- `a95990f` Servidor dedicado: informes de cierre y argumentos para Jugar en red.
- `967c5b5` Editor: Jugar en red (servidor dedicado + N jugadores desde Play) y opciones de CramionPlayer.
- `ecc5776` Manual (docs-src): red 3.0.
- El ultimo: estas notas.

## Pruebas

Compilado en Windows (clang, `build-rm`, con `compila.sh`): CramionCore, CramionServer, CramionPlayer, CramionEditor,
`cramion_sdkgen` y las suites de abajo, sin errores ni avisos nuevos en los archivos tocados. SDK regenerado con
`cramion_sdkgen` (684 funciones, 198 de entidad). Todas con `bajo.sh` (prioridad baja, en silencio), sin GPU ni ventanas.

| Suite | Etiquetas | Resultado |
| --- | --- | --- |
| `CramionNetworkTests` | rapidos red | 192 comprobaciones, 0 fallos |
| `CramionApiNetworkApiTests` | rapidos red | 44, 0 fallos |
| `CramionApiVisualScriptRuntimeTests` | - | 109, 0 fallos |
| `CramionServerCrashTests` (nueva) | rapidos editor | 65, 0 fallos |
| `CramionMultiPlayTests` (nueva) | rapidos editor | 38, 0 fallos |
| `CramionCoroutineTests` | - | 35, 0 fallos (compila `Script.h` + `Api.gen.h` + `EntityApi.gen.inc` del SDK) |
| `CramionCppScriptTests` | lentos | 90, 0 fallos (compila scripts con clang contra el SDK regenerado) |

Y por `ctest -R` las seis rapidas de arriba: 100 % (39,8 s).

Lo nuevo de `CramionNetworkTests` (loopback en el proceso, 127.0.0.1):
- *Cuantizacion y enteros variables*: error <= 0,5 mm a 1 mm de paso (tambien a 5 millones de km), precision
  configurable, NaN/infinitos, smallest-three de 10 bits < 1 grado y casi exacto con 15, q y -q iguales, identidad
  exacta, varint/zigzag y rechazo de enteros cortados o de mas de 10 bytes.
- *Replicacion por deltas*: dos clientes, el primer envio entero y el resto como diferencia (15,3 bytes por objeto con
  la cabecera frente a 31 del protocolo 2), sin bases perdidas, ninguna instantanea con todo quieto y confirmado, y con
  un 35 % de perdida los dos acaban en la posicion final.
- *Presupuesto, prioridad e interes*: con 600 B/s lo inicial llega por partes, lo cercano primero, lo que no cabe
  espera y al final llega todo; 237 bytes en 0,25 s (600 B/s + 128 ahorrados); con radio de 50 m lo lejano no se
  manda y llega al acercarse el jugador.
- *Protocolos distintos*: 2 contra 3 y 3 contra 2 se rechazan con el motivo y la CVar; sin tocar nada, protocolo 2.
- *RPC* con dos clientes: Todos/Otros/Servidor/Dueno/un jugador, con argumentos, objeto y remitente; rechazo del que no
  es dueño (con aviso y sin ejecutarse), `rpcPermission` cualquiera/servidor, RPC publicos del objeto, objeto que no
  existe, tamaño maximo, limite por conexion (39 de 100 aceptados) y RPC no fiable.
- *Modos de envio*: no fiable y secuenciado (los viejos se tiran; la secuencia de 16 bits da la vuelta).
- *Motores anteriores*: cliente 3.0 en un servidor 2.8 (sin RPC, con aviso claro; los modos como mensajes de siempre;
  ningun paquete nuevo) y servidor 3.0 con un cliente 2.8 y otro 3.0 a la vez.
- *Scripts*: `Entity:rpc` sin red y en red hasta `OnNetRpc` ({name, args, from}), `Network.configure/settings/protocol/
  rpcPermission`, prefab con prioridad y RPC publicos.

`CramionServerCrashTests`: el hijo (sin ventana) se cae por acceso nulo (0xC0000005), `abort()` (0xE0000002),
excepcion de C++ sin capturar (0xE06D7363: la coge el filtro de SEH) y `std::terminate` (0xE0000001); cada vez hay un
informe con motivo, contexto, pila, las ultimas lineas de std::cout/std::cerr y la miga a mano, el `.dmp`, la consola
dice donde esta y la marca del siguiente arranque apunta al informe y se borra al leerla.

No ejecutado: el fuzzing (`FuzzNet`, necesita la configuracion con libFuzzer), nada en Linux, y nada con GPU, ventanas
o el editor abierto (prohibido en esta tanda).

## Pendiente y por que

- Prediccion del cliente/reconciliacion y compensacion de lag por hueso: fuera del bloque; el diseño esta en
  `docs-src/pages/red.html#prediccion`.
- Jugar en red y las opciones de CramionPlayer solo se han compilado (no se puede abrir el editor ni ventanas aqui).
- Linux: el codigo de `ServerCrash.cpp` (señales) y de `EditorMultiPlay.cpp` (fork/execve) no se ha compilado en
  esta maquina (solo Windows).
- El fuzzing (`FuzzNet`, `CRAMION_FUZZ`) no se ha ejecutado ni compilado: necesita la configuracion con libFuzzer.
- `componentes-scripting.html`: las dos filas del `NetworkObject` puestas a mano con el formato de `cramion_docgen`
  (no lo corri para no mezclar cambios de otros bloques); al integrar, `cramion_docgen` deberia dejar lo mismo.
- `docs/manual` sin regenerar (lo pedia la tanda).

## Riesgos

- El Welcome de un servidor 3.0 crece 4 bytes: un cliente que comprobara el tamaño exacto lo rechazaria (los de
  Cramion 2.x no lo hacen). El servidor de Node de Horizonz no es servidor 3.0 (no le afecta).
- Un cliente 2.8 conectado a un servidor 3.0 nunca recibe RPC (esperan 2 s su Hello y luego se pierden con un
  aviso); los mensajes no fiables y secuenciados le llegan desde el principio como `sendFast` (corregido en la
  revision: antes decia que no le llegaban los 2 primeros segundos).
- Protocolo 3: el cliente aplica las instantaneas como eventos Transform con la hora del servidor; el suavizado se
  ha probado en consola (loopback), no a ojo en un juego.
- Jugar en red: depende de que `CramionServer.exe` y `CramionPlayer.exe` esten junto al editor (si faltan, lo dice);
  los procesos de los jugadores se cierran con TerminateProcess (sin guardar). El jugador abre el proyecto sin
  exportar (`--project`): es el mismo camino que el juego exportado con otra carpeta, pero no se ha visto en pantalla.
- Servidor dedicado: std::cout/std::cerr pasan por un streambuf propio (migas del informe) que vacia la salida en cada
  salto de linea; con muchisima salida por consola son mas escrituras al sistema que antes.
- Linux sin compilar (ver Pendiente): podria haber errores de compilacion en las ramas `#else` de `ServerCrash.cpp`
  y `EditorMultiPlay.cpp` (revisadas a mano).

## Que probar a mano (GPU / editor)

1. Editor, desplegable de Play > *Servidor dedicado + jugadores* con 2 y 4 jugadores: el servidor arranca, los
   jugadores entran solos, las ventanas en mosaico (en el segundo monitor si lo hay), el editor no pierde el foco,
   solo suena el jugador 1; Play otra vez cierra todo; cerrar el editor con todo abierto los cierra.
2. Lo mismo con una escena con cambios sin guardar (se guarda antes) y con scripts de C++ (usan la DLL del editor).
3. `CramionServer --crash-test 0` (y 1, 2, 3): informe y `.dmp` en `%LOCALAPPDATA%/Cramion/Servers/Crashes`, sin
   cuadros de error; el siguiente arranque lo avisa.
4. Un juego con `net.Replication 1` en servidor y clientes: los objetos se mueven suaves; `Network.stats()` muestra
   `entriesDelta` y pocos bytes; con `net.BandwidthBudget 2000` y muchos objetos, lo cercano se actualiza mas a
   menudo; con `net.InterestRadius 30`, lo lejano no llega.
5. Cliente con `net.Replication 1` contra servidor con 0 (y al reves): `onDisconnected` con el motivo.
6. Horizonz (cliente 3.0 contra su servidor de Node): entra y juega como antes.
7. Un RPC con *RPC públicos* (una palanca que cualquiera puede usar) y otro sin permiso (rechazado con aviso en la
   consola del servidor). Visual Scripting: evento *On Net RPC*.

## Revision

Revision independiente (06/12) de `git diff main...v3-red` entero: red (`Network.h/.cpp`), `NetworkApi`, Visual
Scripting, SDK, `NetworkObject`, servidor dedicado (`ServerCrash`, `ServerMain`), Jugar en red (`EditorMultiPlay*`,
`EditorPhysics`, `PlayerMain`), pruebas, fuzzing y manual. Lo pedido (ROADMAP 3.2: RPC por objeto, no fiables, delta y
presupuesto, informes del servidor dedicado; 3.4: Play con N clientes y servidor) esta cubierto. Comprobado a mano:
sin tocar nada el cable es el del protocolo 2 salvo los 4 bytes del Welcome; el servidor de Node de Horizonz
(`HorizonzServidor/src/red.js`: Welcome sin capacidades, 2 canales, reenvia los `kUser` del canal rapido) sigue
sirviendo a un cliente 3.0; los prefabs y escenas sin `priority`/`public_rpcs` cargan con los valores de antes; el
cambio de vtable de `Script` (`onNetRpc`) queda dentro de la DLL de scripts (el motor no llama a esos virtuales).

### Arreglado en la revision

1. **Hora mezclada en el cliente (protocolo 3)**: si una instantanea llegaba antes que el spawn del objeto (canal no
   fiable aparte; pasa con perdida), el Transform que aplicaba su estado al llegar el spawn llevaba la hora *local*
   y los siguientes la del servidor. `NetworkApi` calcula por objeto el desfase de relojes (el minimo de ahora - hora,
   que solo sube 2 ms por posicion): con un servidor cuyo reloj va por detras, ese objeto podia pasarse muchos minutos
   sin interpolar bien. Ahora lleva la hora del servidor de esa instantanea (`SnapObject::newest_time`).
2. **Hora de la instantanea en f64** (antes f32): `sessionClock` cuenta desde que arranca el proceso; con un
   servidor dedicado encendido 1 dia el float va a pasos de 8 ms y a los 11 dias de 62 ms (instantaneas seguidas con
   la misma hora: la interpolacion a saltos). +4 bytes por instantanea. El protocolo 3 aun no se ha publicado; el 2 no
   cambia (su `kTransform` sigue en f32: ver Limites).
3. **`snap` del cliente crecia sin fin**: una instantanea que llegaba despues del despawn o del cambio de escena
   creaba una entrada que nadie borraba (en una partida larga con objetos que van y vienen, sin limite). Ahora un
   delta sin base no crea nada, y cada 256 instantaneas se quitan las de objetos que no existen y llevan mas de 1024
   instantaneas sin noticias (la de un spawn que aun no llego es reciente y se queda).
4. **Peticiones de reenvio eternas**: un delta sin base de un objeto ya borrado entraba en `resync` y se pedia en
   cada ack para siempre (el servidor ya no lo tiene). Ahora solo se piden objetos que existen, el despawn y el
   cambio de escena los quitan, y como mucho 4096.
5. **Prioridad NaN en `replicate()`**: un cliente puede mandar una posicion NaN de lo suyo (el servidor la acepta);
   la distancia NaN daba una prioridad NaN y el comparador de `std::sort` dejaba de ser un orden valido
   (comportamiento indefinido; con libstdc++, el servidor de Linux, puede salirse del vector). Ahora una distancia
   NaN cuenta como "sin distancia". Y `applySettings` cambia los NaN de los ajustes (de C++ o de la consola) por los
   de por defecto (`std::clamp`/`std::max` los dejaban pasar).
6. **`Network.configure`**: `rotationBits` NaN, infinito o enorme se pasaba a `int` sin mas (indefinido); ahora lo
   no finito se ignora y `rotationBits` se limita a 6..15 como la CVar.
7. **Hello que llega tarde**: lo que esperaba la respuesta del cliente se mandaba en la forma nueva sin mirar lo que
   el Hello decia que entiende; ahora cada paquete guarda su capacidad y lo que no entiende va en la forma antigua (o
   se pierde con el aviso, si es un RPC). El aviso "usa una version anterior del motor" sale una sola vez por jugador
   (antes podia salir dos).
8. **`replicate()` cuantizaba cada objeto una vez por jugador** (giros incluidos): ahora una vez por instantanea, y
   sin jugadores u objetos no hace nada.
9. **Fugas que ya venian de 2.8** y que un servidor dedicado de dias nota: `history_` (historial de
   `lagCompensatedRaycast`) no se borraba con el despawn ni con el cambio de escena (servidor y cliente) y `focus_`
   no se borraba al irse el jugador.
10. **Manual** (`red.html#prediccion`): decia que la prediccion entraria "sin cambiar el protocolo de nuevo"; no es
    asi (las instantaneas no llevan los objetos del propio jugador ni la ultima entrada aplicada). Ahora dice que
    haria falta una ampliacion pequeña con una capacidad nueva.
11. **Pruebas**: el presupuesto se comprobaba con un margen sin explicar (+70 bytes); ahora una vuelta del servidor
    justo antes de medir y +30 bytes (50 ms parado entre esa vuelta y el reloj) explicados. El giro de 10 bits
    pedia > 0,99995 (~1,1 grados, aunque decia "menos de 1 grado"); ahora > 0,99999 (< 0,5 grados; el maximo teorico
    son ~0,15). Grupo nuevo *Cliente con deltas: antes del spawn, despues del despawn* (paquetes hechos a mano con
    `receiveForTest`): hora del servidor (11 dias, en doble) en el spawn tardio y en las siguientes, delta sin base
    pedido y olvidado con el despawn, delta y entera despues del despawn, y `snap` vacio tras 1600 instantaneas.
    Y en *Presupuesto, prioridad e interes*: con una posicion NaN entre 25 cajas, todas siguen llegando. Accesores
    de prueba `snapshotObjects()` y `pendingResyncs()` en `NetworkSession`.
12. **Fuzzing**: la semilla `cliente_v3.bin` lleva la hora en f64. `FuzzNet.cpp` (que nadie habia compilado) pasa
    `clang++ -fsyntax-only -Wall -Wextra` sin avisos; enlazarlo necesita la configuracion con libFuzzer.

### Pruebas de la revision

Compilado con `compila.sh` (`CramionNetworkTests`, `CramionApiNetworkApiTests`, `CramionApiVisualScriptRuntimeTests`,
`CramionServer`, `CramionServerCrashTests`, `CramionMultiPlayTests`): sin errores ni avisos nuevos (los que salen en
`VisualScriptRuntime.cpp`, `AnimApi.cpp`, `Scripting.cpp` y el `getenv` de `NetworkTests.cpp` ya estaban). Antes de
tocar nada, el binario del implementador daba `CramionNetworkTests` 192/0. Despues, con `bajo.sh` y de una en una:

| Suite | Resultado |
| --- | --- |
| `CramionNetworkTests` | 206 comprobaciones, 0 fallos (dos veces; presupuesto: 262 bytes en 0,39 s y 249 en 0,31 s) |
| `CramionApiNetworkApiTests` | 44, 0 fallos |
| `CramionApiVisualScriptRuntimeTests` | 109, 0 fallos |
| `CramionServerCrashTests` | 65, 0 fallos |
| `CramionMultiPlayTests` | 38, 0 fallos |

`CramionPlayer` y `CramionEditor` no se recompilaron (solo cambian por los dos accesores nuevos de `Network.h`, sin
cambio de tamaño de la clase); la integracion los compila igual.

### Limites que quedan (sin arreglar)

- Mensajes secuenciados: la secuencia de 16 bits es por nombre en el que manda y la comparte entre destinos. Si
  alguien manda un nombre a otros mas de 32767 veces entre dos envios a un mismo jugador, ese jugador tira los
  siguientes como viejos hasta que la secuencia da la vuelta. Raro; arreglarlo es una secuencia por destino.
- Protocolo 3: el cliente guarda 24 estados por objeto; con muchas instantaneas por segundo y mucho ping, el
  servidor puede usar una base que el cliente ya tiro (se pide entero: mas bytes, no errores).
- Protocolo 2 (sin cambios, como en 2.8): la hora de `kTransform` va en f32 desde que arranco el proceso del que la
  manda; en un servidor dedicado de muchos dias la interpolacion pierde finura. Cambiarla rompe a los clientes 2.8 y
  a Horizonz.
- Hasta que llega el Hello de un cliente (una ida y vuelta; 2 s si es un 2.8) los RPC a el esperan en cola: un
  mensaje fiable de siempre mandado en ese rato le llega antes que un RPC mandado antes.
- Avisos de RPC rechazados: uno por segundo por nombre, pero la tabla se vacia a los 256 nombres; un cliente que
  cambia de nombre en cada RPC puede llenar la consola del servidor (el limite por conexion no cuenta lo rechazado
  por tamaño).
- Sin compilar ni ver aqui: Linux, el fuzzing enlazado y Jugar en red en pantalla (ver Pendiente).
