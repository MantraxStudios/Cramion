# Notas del bloque NAVEGACION 3.0 (rama v3-nav)

Base: `main` (dd0e5ca, 2.8.0 sin publicar). Worktree `D:/Trabajo/NewProyects/Cramion-v3-nav`, build `build-rm` (Ninja, Release, clang++ de LLVM). Malla horneada, enlaces fuera de malla, areas con coste y tipos de agente.

## Entrada para CHANGELOG.md (estilo de la 2.8.0)

### Navegacion: malla horneada, enlaces, areas con coste y tipos de agente
- **Malla horneada (`<escena>.crnav`)**: *Ventana > Navegacion > Hornear* (o el boton del Inspector del volumen, o la herramienta MCP `bake_navmesh`) guarda la malla de todos los tipos de agente junto a la escena: binario versionado (cabecera `CRNV` v1), indice y baldosas comprimidos con zstd (cada baldosa aparte, con su huella FNV-1a) y, por baldosa, el **hash de sus entradas** (colliders y terrenos que la tocan, volumenes, modificadores y enlaces de su zona, ajustes de la malla y del tipo de agente). Lo cargan el editor al abrir la escena (y en Play), **CramionPlayer** (tambien al cambiar de nivel con `Scene.load`) y el **servidor dedicado**: la baldosa cuyo hash coincide entra al momento; la que no, **se genera como siempre** (una escena que cambio despues de hornear nunca usa una malla vieja). La generacion en tiempo real y los obstaculos dinamicos siguen igual, encima. Con World Partition, volver a hornear conserva las baldosas de lo que no esta cargado. Un `.crnav` roto, cortado o de una version mas nueva no se usa (la consola dice por que) y una baldosa con los datos rotos se genera sola. Va con el juego exportado (la exportacion ya empaqueta todo `Assets`). *Borrar horneado* y *Reconstruir todo* vuelven a generar. CVar `nav.UseBakedMesh` (1; 0 = se genera siempre).
- **Enlaces (`NavMeshLink`, el Off-Mesh Link / NavLinkProxy)**: inicio y fin locales a la entidad, ancho (una conexion por metro, hasta 8), uno o dos sentidos, area y coste propio. Los agentes lo cruzan **en linea recta** a su velocidad y avisan con **`OnNavLinkStart` / `OnNavLinkEnd`** (scripts de C++: `onNavLinkStart(const NavLinkEvent&)` / `onNavLinkEnd`, con el enlace, desde, hasta y el area; Visual Scripts: evento **On Nav Link** Start/End/Any; mensajes `OnNavLinkStart/End` con `{type, link, from, to, area}`); `entity().isOnNavLink()` mientras cruza. Si DetourCrowd sube al agente a un enlace por su cuenta, se sigue igual (y con los mismos eventos). *Crear > Navegacion > Enlace de navegacion*; gizmo con el arco, los extremos, el ancho y una flecha si es de un sentido; en la malla (P) las conexiones enganchadas.
- **Areas con coste**: tabla del proyecto en `ProjectSettings/Navigation.json` (hasta 14 ademas de *Suelo* y *Evitar*, con nombre y coste por metro; *Ventana > Navegacion > Areas*). El `NavModifier` tiene la zona nueva **Area del proyecto** (marca su caja con un area; si el area no existe no hace nada). Cada `NavAgent` tiene sus **costes y mascara** (*Tipo y areas*: lista de areas con su coste o *Se puede pisar* desmarcado). `Navigation.setAreaCost` cambia el coste en el juego (al parar el Play del editor vuelven los del proyecto). La malla se pinta del color de cada area.
- **Tipos de agente** (nombre, radio, altura, escalon y pendiente): el principal (los valores de siempre, con nombre, *Humanoide*) y hasta 15 mas; **una malla y una multitud por tipo**. `NavAgent.agent_type` y `CrowdSpawner.agent_type` eligen el tipo (vacio o desconocido = el principal). *Ver malla de* elige que malla se dibuja.
- **API de scripts** (y SDK de C++ por `Api.gen.h`): `Navigation.agentTypes()`, `areas()`, `areaCost(area)`, `setAreaCost(area, coste)`, `isReadyFor(tipo)`, `findPathFor(filtro, desde, hasta)`, `projectPointFor(filtro, punto, radio)`, `randomPointFor(filtro, centro, radio)`, `raycastFor(filtro, desde, hasta)` (filtro = nombre del tipo o `{type, avoid = {areas}, costs = {area = coste}}`), `bakeStatus()`; `entity.navAgentType`, `entity.isOnNavLink`. En C++ ademas `Script::onNavLinkStart/onNavLinkEnd` y `struct NavLinkEvent`.
- **MCP**: `bake_navmesh`, `navmesh_state` y `set_navigation_settings` (tipos de agente y areas).
- **Sin nada de esto, todo como antes**: sin `.crnav` la malla se genera al abrir la escena; sin areas ni tipos hay una sola malla (Suelo y Evitar) y `Navigation.json` se escribe igual que en la 2.8.0 (las claves nuevas solo aparecen si se usan); las escenas, prefabs y `.crdata` de antes cargan igual (campos nuevos al final, con su valor neutro). Sin activar nada no cambia ninguna conducta: la optimizacion por visibilidad de DetourCrowd solo se quita a los agentes con costes propios o cuando el proyecto tiene areas (no mira los costes y cortaria por un area cara).

## Archivos tocados
Nuevos:
- `CramionCore/include/CramionCore/navigation/NavMeshFile.h`, `CramionCore/src/asset/NavMeshFile.cpp`: formato `.crnav` (lectura/escritura, zstd; va en CramionAssets, que ya enlaza zstd).
- `docs-src/pages/navegacion.html` (manual) y su entrada en `docs-src/pages.json` (despues de *Ventanas de herramientas*).
- `NOTAS-V3-nav.md` (este archivo).

Motor (CramionCore):
- `include/CramionCore/navigation/Navigation.h`, `src/navigation/Navigation.cpp`: componentes (`NavMeshLink` nuevo; `NavModifier.area_name` y la zona *Area del proyecto*; `NavAgent.agent_type` y `NavAgent.areas`), `NavigationSettings` (tipos de agente y areas, con `Navigation.json` compatible), `NavFilter`, `NavLinkEvent`, `NavBakeReport/NavBakeStatus`, `navMeshFile()`, `loadSceneNavMesh()`.
- `src/navigation/NavigationSystem.cpp`: una capa (malla + multitud + depuracion) por tipo de agente, areas y costes en los filtros de Detour, enlaces como off-mesh connections (con escalera de costes), cruce de enlaces en linea recta con eventos, hash estable de las entradas por baldosa, cache de baldosas horneadas, CVar `nav.UseBakedMesh`.
- `include/CramionCore/ai/Crowd.h`, `src/ai/Crowd.cpp`: `CrowdSpawner.agent_type` (el tipo de los agentes que crea).
- `src/scripting/native/RigApi.cpp` (`registerNavigation3`: funciones de `Navigation` y metodos de entidad nuevos, mensajes `OnNavLinkStart/End`), `src/scripting/VisualScript.cpp` (evento *On Nav Link*), `src/scripting/native/VisualScriptRuntime.cpp` (lo dispara).
- `sdk/cramion/Script.h` (`NavLinkEvent`, `onNavLinkStart/onNavLinkEnd`), `sdk/cramion/Api.gen.h` y `sdk/cramion/EntityApi.gen.inc` (regenerados con `cramion_sdkgen`, no a mano).
- `tools/DocGen.cpp`: descripciones de `NavModifier` y `NavMeshLink` para la referencia de componentes.
- `tests/NavigationTests.cpp` (horneado, enlaces, areas, tipos, scripting 3.0, ajustes 3.0), `tests/native/RigApiTests.cpp` (API nueva sin sistema de navegacion).

Editor, juego y servidor (CramionEditor):
- `src/EditorNavigation.cpp`: Hornear / Borrar horneado, estado del `.crnav`, *Tipos de agente* y *Areas* en la ventana Navegacion, *Ver malla de* (tipo dibujado), gizmos de `NavMeshLink` y colores por area, inspector del modificador y del agente (avisos de nombres que no existen), *Crear > Navegacion > Enlace de navegacion*, herramientas MCP.
- `src/EditorApp.h` (6 declaraciones y 4 miembros junto a los de navegacion), `src/EditorApp.cpp` (carga el `.crnav` en `newScene`/`openScene`), `src/EditorPhysics.cpp` (en Play, al cambiar de escena, y al salir de Play), `src/EditorInspector.cpp` (icono y gancho del inspector), `src/EditorMcp.cpp` (3 herramientas).
- `player/PlayerMain.cpp`: carga el `.crnav` de la escena al empezar y en cada `Scene.load` (tambien la asincrona).
- `server/ServerMain.cpp`: lo carga antes de generar la malla.

Documentacion: `docs-src/pages/componentes-navegacion.html`, `componentes-ia.html` y la linea de `NavMeshLink` en `componentes.html` (regenerados con `cramion_docgen`; de su salida solo se dejaron los cambios de navegacion: el resto de paginas de componentes ya estaba desfasado en `main` y no es de este bloque).

## CVars
- `nav.UseBakedMesh` (bool, 1, guardada): cargar las baldosas de la malla horneada cuyas entradas no cambiaron. 0 = generar siempre (para comparar o si un `.crnav` diera problemas).

## API
Scripts (C++ por el SDK, Visual Scripts por los nodos que salen del registro; filtro = nombre del tipo, o `{type, avoid = {areas}, costs = {area = coste}}`):
- `Navigation.agentTypes()` -> lista de nombres (el primero, el principal).
- `Navigation.areas()` -> 16 nombres por indice (0 Suelo, 1 Evitar, 2..15 las del proyecto; "" = hueco).
- `Navigation.areaCost(area)`, `Navigation.setAreaCost(area, coste)` (area por nombre o indice; coste < 0 = el del proyecto) -> numero / booleano.
- `Navigation.isReadyFor(tipo)`.
- `Navigation.findPathFor(filtro, desde, hasta)`, `projectPointFor(filtro, punto, radio)`, `randomPointFor(filtro, centro, radio)`, `raycastFor(filtro, desde, hasta)`: las de siempre para un tipo o con costes/mascara.
- `Navigation.bakeStatus()` -> `{loaded, fileTiles, reused, rebuilt, file}`.
- Entidad: `navAgentType()` (nombre del tipo del agente), `isOnNavLink()`.
- Eventos: `Script::onNavLinkStart(const NavLinkEvent&)` / `onNavLinkEnd` (`link` Entity, `from`, `to` Vec3, `area` texto); mensajes `OnNavLinkStart` / `OnNavLinkEnd` con `{type, link, from, to, area}`; nodo de evento *On Nav Link* (`event.nav_link`, opcion Evento = Start/End/Any; salidas Enlace, Desde, Hasta, Area).
- Lo de antes no cambia (`findPath`, `projectPoint`, `randomPoint`, `raycast`, `isReady`, `moveTo`... usan el tipo principal y los costes del proyecto).

Motor (`cramion::navigation`):
- Componentes: `NavMeshLink {start, end, width, bidirectional, area, cost}`; `NavModifier::area_name` con `NavArea::Custom`; `NavAgent::agent_type` y `NavAgent::areas` (`NavAreaOverride {area, walkable, cost}`); `CrowdSpawner::agent_type`.
- `NavigationSettings`: `agent_name`, `agent_types` (`NavAgentType {name, radius, height, max_step_height, max_slope}`), `areas` (`NavAreaType {name, cost}`), `agentTypeCount/agentType/findAgentType/forAgentType/findArea/areaName/areaCost`.
- `NavigationSystem`: `saveBaked(file, report, error)`, `loadBaked(file, error)`, `forgetBaked()`, `bakeStatus()`; `agentTypeCount()`, `stats(tipo)`, `debugMesh(tipo)`, `ready(tipo)`; `setAreaCost/areaCost/resetAreaCosts` (este ultimo de la revision: el editor lo llama al parar Play); `findPath/projectPoint/randomPoint/raycast(..., const NavFilter&)`; `agentType(agente)`, `onLink(agente)`, `takeLinkEvents()`.
- Libres: `navMeshFile(escena)` (`<escena>.crnav`), `loadSceneNavMesh(nav, escena, error)` (sin archivo no es error; un archivo malo se explica y se genera).
- Formato `.crnav` (`NavMeshFile.h`): cabecera de 64 bytes (`CRNV`, version 1, hash total, tamanos y FNV-1a del indice), indice con zstd (datos del horneado en JSON, tipos de agente con sus medidas y, por baldosa, tipo, x, z, hash de entradas, tamanos, posicion y FNV-1a) y las baldosas, cada una comprimida aparte (en memoria se quedan comprimidas hasta que se usan).

MCP (editor): `bake_navmesh` (sin argumentos), `navmesh_state`, `set_navigation_settings {agent_name, agent_types: [{name, radius, height, max_step_height, max_slope}], areas: [{name, cost}]}`.

## Pruebas y resultado
Compilado con `compila.sh` en `build-rm` (Release, clang): CramionNavigationTests, CramionApiRigApiTests, CramionApiVisualScriptRuntimeTests, CramionSceneChangeTests, CramionApiFeatures24ApiTests, CramionCoroutineTests, CramionCppScriptTests, CramionTemplateTests, cramion_sdkgen, cramion_docgen, **CramionEditor, CramionPlayer y CramionServer**: sin errores y sin avisos nuevos en los archivos tocados. Pruebas con `bajo.sh`, una a una, sin ventanas:

| Prueba | Resultado |
|---|---|
| CramionNavigationTests | **113 comprobaciones, 0 fallos** (44 de antes + 69 nuevas) |
| CramionApiRigApiTests | 69, 0 fallos (6 nuevas: API 3.0 sin sistema de navegacion) |
| CramionApiVisualScriptRuntimeTests | 109, 0 fallos |
| CramionSceneChangeTests | 63, 0 fallos |
| CramionApiFeatures24ApiTests | 111, 0 fallos |
| CramionCoroutineTests (compila el SDK: `Script.h` y `Api.gen.h`) | 35, 0 fallos |
| CramionCppScriptTests (scripts de C++ compilados con el SDK nuevo) | 90, 0 fallos |
| CramionTemplateTests (crea, compila y juega las plantillas, dos con navegacion) | 146, 0 fallos |

Lo que pide el bloque, en CramionNavigationTests:
- **Guardar/cargar da la misma malla y caminos**: *todas las baldosas salen del archivo (ninguna se genera)* (32 de 2 tipos), *la misma malla (poligonos de los dos tipos)*, *los mismos triangulos*, *los mismos caminos (los dos tipos)*.
- **El hash invalida la malla**: *mover un collider invalida solo las baldosas que toca* (16 del archivo, 16 generadas) *y el camino es el de la escena de ahora*; *otro radio de agente: ese tipo se genera, el otro se sigue cargando*; *una baldosa con los datos rotos se genera (solo esa)*; un `.crnav` cortado o de una version mas nueva no se lee; con `nav.UseBakedMesh 0` se genera todo; *Reconstruir genera todo*.
- **Obstaculos y regeneracion siguen**: *en marcha, mover un obstaculo rehace sus baldosas sobre la malla horneada*, y las de antes (*mover un collider solo rehace sus baldosas*, rendimiento).
- **Teselas**: *volver a hornear con una tesela sin cargar conserva sus baldosas* y *al cargar la tesela sus baldosas salen del archivo*.
- **Camino por un enlace**: *sin enlace no se cruza el hueco*, *el camino pasa por el enlace*, solo de ida, con ancho, *el agente cruza el hueco por el enlace*, *eventos de inicio y fin con su enlace y sus extremos*, *vuelve por el mismo enlace*.
- **El coste desvia el camino**: *un area cara se rodea* (Agua a coste 20: 19,2 m), *con su propio coste (NavFilter) la cruza*, *setAreaCost cambia los caminos al momento*, mascara (*sin el bit del area (mascara) no la pisa*), un agente con su propio coste (*el gato se aparto 5,29 m*).
- **Dos tipos de agente, caminos distintos**: *el humanoide pasa por el hueco* (16,0 m) y *el gigante no cabe y rodea el muro* (37,8 m); *cada agente va en la multitud de su tipo*.
- Scripting 3.0 (todas las funciones nuevas, `OnNavLinkStart/End` en los scripts de C++ y el nodo *On Nav Link*) y Ajustes 3.0 (*sin tipos ni areas el archivo no cambia*; los componentes nuevos se guardan en la escena).
- Rendimiento (la prueba de siempre): 400 x 400 m con 3000 cajas, 1764 baldosas en 3,1-3,3 s; frame sin cambios 1,4-1,8 ms; mover una caja: 2 baldosas, lista en 5-10 ms.

## Pendiente
- **Nada visto en pantalla** (prohibido abrir el editor, Play o el juego en esta tanda): gizmos de los enlaces y colores por area, ventana Navegacion (Hornear, Tipos de agente, Areas, *Ver malla de*), inspectores del modificador y del agente, *Crear > Navegacion > Enlace de navegacion*, las herramientas MCP con el editor abierto, CramionPlayer con una escena horneada y un juego exportado con su `.crnav`. Todo compila; la logica esta probada en consola (ver *Probar a mano*).
- **Android**: no compilado en este bloque (cambia CramionCore; `NavMeshFile.cpp` va en CramionAssets, que ya usa zstd en Android). Compilar `cramion_android_*` en la integracion.
- **Manual**: `docs/manual` sin regenerar (lo hace `build_manual.py`, que ademas saca `cpp-navigation.html` del SDK con las funciones nuevas). Las demas paginas `componentes-*.html` estan desfasadas en `main` desde antes (no se tocaron aqui): pasar `cramion_docgen docs-src/pages` en la integracion.
- **Agentes de tipos distintos no se esquivan entre si** (una multitud por tipo, como pide el bloque; un humano y un troll pueden solaparse). Si hiciera falta: separacion por fuerzas entre multitudes.
- **El cruce de un enlace es en linea recta** a la velocidad del agente (sin arco de salto ni curva propia): la animacion la pone el juego con `OnNavLinkStart/End` (o el nodo *On Nav Link*).
- **Hornear espera en el hilo del editor** a que la malla termine (hasta 2 min; normalmente ya esta al dia porque el editor la genera sola). En escenas enormes con la malla a medias la ventana se queda parada ese rato. Mejorable: hornear en segundo plano con barra de progreso.
- **World Partition**: al volver a hornear se conservan las baldosas del `.crnav` anterior que quedan fuera de los volumenes cargados (las teselas sin cargar), de los tipos de agente que siguen existiendo. Tambien se quedan las de un volumen borrado: no hacen dano (solo se usarian si algo vuelve a cubrirlas con las mismas entradas) pero ocupan; *Borrar horneado* y volver a hornear las limpia. No hay prueba de consola con teselas de verdad (solo la logica de conservar lo que no esta activo).

## Riesgos
- **Baldosas regeneradas sin necesidad (rendimiento, no errores)**: el hash de cada baldosa sale de lo que guarda la escena (posicion, grados y escala de la cadena de padres; el cuaternion redondeado), de los datos de los colliders, de los vertices de las mallas de colision y de las alturas del terreno. Si el juego exportado cargara una malla de colision con otros vertices que el editor (otra compresion/LOD, o el *static batching* de la exportacion, que hace que la colision de lo combinado salga de la pieza del modelo y no de la del actor dibujado), esas baldosas se generarian en el juego en vez de cargarse. Nunca se usa una baldosa con entradas distintas. Comprobar con `Navigation::bakeStatus()` en el juego exportado (`reused` deberia ser casi el total). Al empezar, los MeshCollider cuyo modelo aun no ha llegado no cuentan (igual que antes de esta version): sus baldosas se generan sin ellos un momento y, al llegar el modelo, se cargan del archivo.
- **Algo que cambie la malla y no este en el hash** haria usar una baldosa vieja: si se cambia `buildTile` o se sube Recast/Detour hay que subir `kBuilderVersion` (NavigationSystem.cpp); si el terreno gana datos que cambian la malla (agujeros...), sumarlos en `sourceHash` (hay un comentario en los dos sitios). Mientras tanto, `nav.UseBakedMesh 0` lo apaga.
- **Cruce de enlaces**: el motor lleva al agente por el enlace (DetourCrowd queda en su estado fuera de malla); un agente con Rigidbody dinamico se coloca cada frame sin fisica mientras cruza. Probado en consola (eventos, llegada, vuelta); falta verlo con animaciones y con Rigidbody.
- **Optimizacion por visibilidad de DetourCrowd**: se quita a los agentes con costes propios y a todos cuando el proyecto tiene areas (no mira los costes). Algo mas de CPU por agente solo en esos casos; sin areas, igual que antes.
- **Memoria**: las baldosas del `.crnav` se quedan comprimidas en memoria (para volver a cargarlas al regenerar o al cargar teselas); con mallas muy grandes son unos MB mas.
- **Ficheros compartidos**: cambios cortos en `EditorApp.h/.cpp`, `EditorPhysics.cpp`, `EditorInspector.cpp`, `EditorMcp.cpp`, `PlayerMain.cpp`, `ServerMain.cpp`, `Script.h`, `Api.gen.h`/`EntityApi.gen.inc` (regenerados: si otro bloque tambien anade API, volver a pasar `cramion_sdkgen` tras fusionar en vez de resolver el conflicto a mano).

## Probar a mano (GPU / editor)
1. Proyecto con una escena con NavMeshBounds, suelo y un muro. *Ventana > Navegacion*: la malla se genera como siempre (P la muestra).
2. Guardar la escena, pulsar **Hornear**: mensaje con baldosas/KB y `Escena.crnav` junto al `.crscene`. Cerrar y abrir la escena: la ventana dice *N del archivo, 0 generadas* y la malla aparece al momento.
3. Mover el muro y volver a abrir la escena sin hornear: solo se generan las baldosas del muro (*N del archivo, M generadas*). *Borrar horneado* quita el archivo; *Reconstruir todo* genera todo.
4. *Crear > Navegacion > Enlace de navegacion* sobre un hueco o un muro bajo: arco con extremos y ancho en la escena; con P, la conexion enganchada. Un NavAgent con `moveTo` al otro lado cruza por el enlace; un script con `onNavLinkStart/End` (o el nodo *On Nav Link*) recibe los eventos. Probar *En los dos sentidos* desmarcado.
5. *Areas*: anadir "Agua" con coste 10, un NavModifier con zona *Area del proyecto* y area Agua: la malla se pinta de su color y los caminos la rodean. En el agente, *Tipo y areas*: Agua con *Se puede pisar* desmarcado (nunca la pisa) o con coste 1 (la cruza).
6. *Tipos de agente*: anadir "Gigante" (radio 1,5): *Ver malla de* Gigante muestra su malla (no pasa por puertas estrechas); un NavAgent con tipo Gigante rodea. Hornear con dos tipos y reabrir: los dos se cargan del archivo.
7. Play con la escena horneada (y `Scene.load` a otra escena horneada); Exportar el juego: el `.crnav` va en el paquete y CramionPlayer lo carga (`Navigation::bakeStatus()`: casi todo en `reused`; `rebuilt` tambien cuenta las baldosas que se generaron un momento antes de que llegaran sus mallas de colision, que despues se cargan del archivo). Servidor dedicado: arranca con la malla del archivo.
8. MCP: `navmesh_state`, `set_navigation_settings` con un tipo y un area, `bake_navmesh`.
9. Escena vieja sin nada de esto (y un proyecto con su `Navigation.json` de la 2.8.0): todo igual que antes y el `Navigation.json` no cambia.
10. (Revision) Navegacion con un mundo grande: alejarse mas de 2 km del centro en el juego exportado y hacer `Scene.load` a otra escena horneada: `Navigation::bakeStatus()` de la nueva con casi todo en `reused`. En el editor, Play con `Navigation.setAreaCost` y parar: los caminos vuelven a los costes del proyecto.

## Revision (06/12/2026)

Revision independiente de `git diff main...v3-nav` (5dab835 al empezar): motor, editor, juego, servidor, SDK, pruebas y manual, mirando sobre todo compatibilidad, hilos, fugas, coste cuando no se usa y si las pruebas prueban lo que dicen.

### Comprobado (sin cambios)
- `.crnav`: cabecera, indice y cada baldosa validados (tamanos, version, FNV-1a; una entrada del indice que apunta fuera del archivo no se lee); se escribe a `.tmp` y se renombra. `pristineTileData` deja los bytes iguales a la salida de `dtCreateNavMeshData` (enlaces a 0, `firstLink`, vertices de las conexiones desde `con.pos`): lo que se carga es exactamente lo que se habia generado.
- Hash por baldosa: entra todo lo que lee `buildTile` (volumenes, modificadores activos, fuentes con su cadena de transformaciones y sus datos, vertices de las mallas de colision, alturas del terreno, enlaces que empiezan en la zona con borde, `nav_offset`, `kBuilderVersion` y los ajustes de cada tipo). Los dos huecos menores, en *Riesgos*.
- Compatibilidad: escenas, prefabs y `.crdata` de antes cargan igual (campos nuevos al final con su valor neutro; `area_name` solo se escribe con la zona *Area del proyecto*); un `Navigation.json` de la 2.8.0 se vuelve a escribir igual; sin areas el filtro de Detour es el de `main` y `DT_CROWD_OPTIMIZE_VIS` sigue como antes.
- Hilos: los trabajos llevan copias (geometria, modificadores, enlaces y ajustes por tipo); la epoca y la version descartan lo viejo; `clear`/`resetTiles` descuentan `in_flight`; las baldosas del archivo entran en el hilo principal.
- Carga: editor (abrir y nueva escena, Play, `Scene.load` en Play y al parar), CramionPlayer (al empezar y con `Scene.load`, tambien la asincrona) y servidor (antes de `waitForBuild`); la exportacion empaqueta todo `Assets`, asi que el `.crnav` va con el juego. Los `.obj` de CramionPlayer y CramionServer son posteriores al ultimo cambio de sus fuentes y lo que cambio despues no les afecta.
- Enlaces: el cruce propio sube al agente antes que DetourCrowd; si DetourCrowd lo sube solo, se sigue por la conexion de la baldosa (`findConnectionByEnd`); los huecos de la multitud se aparcan hasta que DetourCrowd suelta su animacion (`removeAgent` no la limpia) y `resetAgents` rehace las multitudes.
- Pruebas: ninguna comprobacion de `main` se quito ni se aflojo (Rendimiento con los mismos umbrales); las nuevas comparan de verdad (poligonos, triangulos y caminos iguales tras cargar; baldosas del archivo contadas por `bakeStatus`).

### Arreglado en la revision
1. **Coste sin enlaces** (`NavigationSystem.cpp`, `stepLinks`): calculaba las esquinas del pasillo (`findCorners`) de cada agente que camina, en cada frame, aunque la escena no tuviera ningun `NavMeshLink`: trabajo de la 3.0 sin usarla. Ahora, sin enlaces, no hace nada (las conexiones que queden en una baldosa de un enlace recien borrado las sigue `afterCrowd`, como las que sube DetourCrowd por su cuenta).
2. **Los costes de area de Play se quedaban en el editor**: lo que cambiaba `Navigation.setAreaCost` en Play seguia al parar (consultas del editor) y en el siguiente Play, que empezaba con los costes del anterior. Nuevo `NavigationSystem::resetAreaCosts()`; `EditorPhysics.cpp` lo llama al salir de Play, junto a `resetAgents` (una linea). En CramionPlayer siguen valiendo entre escenas, como `NavMesh.SetAreaCost` de Unity. Manual: una frase en `navegacion.html`.
3. **Malla horneada y origen flotante**: el hash de cada baldosa lleva `nav_offset` (el espacio de la malla), que en CramionPlayer es la suma de los desplazamientos del origen y no se pone a 0 al cambiar de escena (en el editor sigue al origen del mundo). Si al hacer `Scene.load` el origen estaba desplazado (el jugador a mas de ~2 km del centro), esa escena y todas las que se cargaban despues no reutilizaban su `.crnav`, y una escena guardada lejos del 0 tampoco: se generaba todo (correcto, pero sin ahorro, justo en los mundos grandes). Ahora el `.crnav` guarda su `nav_offset` (clave nueva en el JSON del indice; sin cambiar el formato) y `loadBaked` lo adopta si la navegacion esta vacia (recien abierta la escena: sin volumenes, fuentes, baldosas ni agentes). Con malla ya generada no se toca (moveria lo que hay). Los `.crnav` sin la clave se cargan como antes.

### Pruebas tras la revision
Compilado con `compila.sh` en `build-rm`: CramionNavigationTests, CramionApiRigApiTests, CramionSceneChangeTests y CramionEditor (que vuelve a enlazar CramionPlayer y pasa `cramion_sdkgen`: el SDK generado no cambia). Sin errores y sin avisos en lo tocado (los avisos del log son de antes y de otros archivos: `getenv`, `sscanf`, `localtime`...). Pruebas con `bajo.sh`, una a una:

| Prueba | Resultado |
|---|---|
| CramionNavigationTests | **116 comprobaciones, 0 fallos**, dos pasadas (las 113 de antes y 3 nuevas: *con el origen movido antes de cargar, las baldosas salen del archivo* (32 de 32, 0 generadas), *con malla ya generada, cargar el .crnav no mueve su espacio* y *resetAreaCosts vuelve a los costes del proyecto*) |
| CramionApiRigApiTests | 69, 0 fallos |
| CramionSceneChangeTests | 63, 0 fallos |

Rendimiento: antes de tocar nada, con tres compilaciones de otros bloques a la vez y la prueba a prioridad baja, *sin parar el frame del editor* fallo una vez (frame sin cambios 19,7 ms; malla completa 9,4 s). No era del bloque: sin enlaces, areas ni `.crnav` ese frame hace lo mismo que en `main` (mismo `scanSources`/`signatureOf`, `scanLinks` con la vista vacia y `tryBaked` sale al momento). Despues de la revision, dos pasadas con la misma carga: frame sin cambios 1,89 y 1,68 ms, mover una caja 1,22 y 1,27 ms, malla completa 4,1 y 2,1 s. El umbral (16 ms) no se toco.

### Riesgos y limites que quedan
- **Origen distinto al hornear y al guardar**: con el arreglo 3 la malla horneada vale si la escena se abre con el mismo origen del mundo con el que se horneo (lo normal: 0). Hornear con la camara del editor a mas de ~2 km del centro y guardar con otro origen hace que se genere todo hasta volver a hornear (correcto; `bakeStatus` lo muestra).
- **Terreno mas fino que la malla** (celda del terreno menor que la de la navegacion: se muestrea a saltos): donde empiezan los saltos depende del borde del tipo mas ancho (`maxBorder`), que no entra en el hash de los demas tipos. Anadir un tipo mas ancho no invalida las baldosas horneadas de los otros: siguen valiendo, pero una regenerada puede muestrear el terreno un poco distinto que la del archivo (como ya pasa entre baldosas vecinas, que empiezan los saltos en sitios distintos). Si se quisiera exacto: sumar `maxBorder` en `tileInputs` (los `.crnav` hechos hasta ahora se generarian una vez).
- **Costes de area menores que 1** se aceptan (desde 0); el A* de Detour supone coste >= 1, asi que el camino puede no ser el mas corto (siempre valido). Unity tiene el mismo limite.
- `bakeStatus().rebuilt` cuenta tambien las regeneraciones en marcha (obstaculos que se mueven) y las de antes de llegar las mallas de colision.
- **Ids de enlace de 32 bits** (hash del UUID): una colision haria que el evento diga otro enlace (despreciable con cientos de enlaces).
- Con un `.crnav` cargado, **esculpir el terreno** vuelve a calcular el hash de todas sus alturas una vez por cambio, al rehacer sus baldosas (decenas de ms por trazo en un terreno de 4k x 4k). Solo con malla horneada cargada.
- El limite de trabajos en marcha (3 por hilo) tambien frena cuantas baldosas del archivo entran por frame cuando hay mucho que generar (algun frame mas, sin errores).
- **Renombrar o mover la escena** no mueve su `.crnav` (como el `.crrefl`): se genera hasta volver a hornear.
- Hornear sigue esperando en el hilo del editor (ver *Pendiente*). Nada de lo anterior se ha visto en pantalla (ver *Probar a mano*, punto 10 para lo de la revision).
