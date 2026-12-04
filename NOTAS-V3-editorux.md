# Notas del bloque EDITORUX (rama v3-editorux)

Base: `dd0e5ca` (main, 2.8.0 sin publicar). Bloque `v3-editorux` de la tanda 3.0 (ROADMAP 3.4, UX del editor):
**seleccion por recuadro**, **ajuste a vertice y a superficie**, **bajar al suelo**, **Consola nueva** (hora, niveles
con contadores, agrupar, buscar, ir al objeto, sin recorrer el log con el mutex cada frame), **filtro de la Jerarquia
con cache y prefijos** (`t:` `l:` `p:`), **disposiciones con nombre**, **escala de la interfaz** y **atajos
configurables** (archivo + pestana en Preferencias). Solo toca el editor: nada de escenas, prefabs, `.crdata`, scripts,
mundos ni juegos (ni del SDK ni de la API de scripts). Lo nuevo de este PC se guarda en
`%LOCALAPPDATA%/Cramion/Settings` (`EditorPreferences.ini`, `EditorShortcuts.ini`, `Layouts/<nombre>.ini`); sin esos
archivos todo arranca con los valores de siempre. **Nada se ha visto todavia en el editor** (prohibido abrirlo en esta
tanda): la logica esta separada de ImGui y probada en consola (`CramionEditorUxTests`); el editor compila.

Estado: **compila** (`CramionEditor` y `CramionEditorUxTests`, Release, Windows; sin avisos nuevos) y **la suite
pasa** (175 comprobaciones, 0 fallos). Commits en `v3-editorux`: `963d6e0` (logica y pruebas), `918a61a`
(editor), `5973dd1` (manual) y el ultimo (terreno al bajar al suelo, probado, y este archivo).

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Editor: recuadro, ajustes al mover, Consola, filtro de la Jerarquia, disposiciones, escala y atajos
- **Seleccion por recuadro en la vista Escena** (como Unity/Unreal): arrastrar con el boton izquierdo desde un sitio libre (fuera del gizmo, de las asas y de los botones de la vista). Sin teclas sustituye la seleccion, **Mayus suma** y **Ctrl alterna**; `Esc` lo cancela; con menos de 4 px de arrastre no hay recuadro (el clic sin arrastrar elige como siempre). Por defecto elige la **raiz** de lo que toca, como el primer clic; las luces, camaras, decals, particulas, agua y camaras de cine entran por la posicion de su icono (con los gizmos a la vista). En *Editar > Preferencias > Vista de Escena*: que entre lo que **toca**, lo que queda **entero dentro** o **segun la direccion** (a la izquierda toca, en verde; a la derecha entero, en azul), la raiz o la pieza, y apagarlo (arrastrar vuelve a no hacer nada).
- **Ajuste a vertice** (mantener `V`): el gizmo se esconde y un cuadrado marca el vertice de la seleccion mas cercano al raton (de la malla en memoria; sin malla, las esquinas de su caja o el pivote); con el raton sobre el, arrastrar mueve la seleccion para que ese vertice caiga en el vertice de otro objeto bajo el raton (radio en Preferencias, 24 px) o, sin ninguno cerca, en el plano de la pantalla. Un paso de deshacer por arrastre.
- **Ajuste a superficie** (mantener `Ctrl+Mayus` mientras se arrastra el gizmo de mover): la caja de la seleccion se apoya por la cara que mira a la superficie bajo el raton (triangulos de las mallas en memoria hasta 300 000 por malla, si no su caja; terrenos, salvo con la camara debajo; si no hay nada, el plano y = 0), con el punto y la normal dibujados. Al soltar las teclas el gizmo sigue como siempre.
- **Bajar al suelo** (`Fin` o *Editar > Bajar al suelo*): cada objeto elegido baja o sube hasta apoyar su caja en lo que tiene debajo: cinco rayos (centro y esquinas) desde la mitad de su caja (lo que tiene encima, como una taza en la mesa, no cuenta) y, el que no toca nada, desde encima de la caja; sin contar la seleccion; se queda el suelo mas alto. Hundido en parte en un terreno, sube a su superficie; del todo bajo el (una cueva, un sotano), baja a lo que tenga debajo (el plano y = 0 solo cuenta fuera de los terrenos). Sin nada debajo no se mueve y lo dice la Consola. Un paso de deshacer.
- **Consola**: **hora** de cada linea (`EditorLog::Entry::time_ms`), **Info / Avisos / Errores con su contador** (clic: ocultar o mostrar), **agrupar** las lineas iguales (mismo texto y nivel) con cuantas son, **buscar** sin mayusculas ni tildes, **ir al objeto** (doble clic o menu: por UUID, por nombre entre comillas o parentesis, o los objetos con el script / grafo nombrado; si no hay ninguno, abre el script), copiar la linea (`Ctrl+C`) o lo que se ve. Solo dibuja las filas visibles tambien con un filtro puesto (antes, con texto en el buscador, recorria y dibujaba todas). Ya no recorre el log con su mutex cada frame para contar avisos y errores: `EditorLog::total()` y `clears()` son atomicos y solo se copia lo nuevo (`console::Model` mantiene contadores, grupos y filas filtradas al anadir).
- **Filtro de la Jerarquia con cache y prefijos** (como el de Unity): nombre, `t:` componente (nombre o etiqueta del Inspector: `t:Light`, `t:luz`), `l:` capa (nombre o numero), `p:` instancias de prefab (`p:` solo: todas), `-` delante niega, comillas para espacios; todo a la vez, sin mayusculas ni tildes. El resultado se guarda y solo se rehace al cambiar el texto o la estructura del mundo (`World::structureVersion`) o cada segundo (renombrar, cambiar de capa); antes pasaba a minusculas el nombre de todas las entidades cada frame.
- **Disposiciones con nombre** (*Ventana > Disposiciones*): guardar, cargar, sustituir y borrar la colocacion de los paneles (secciones `[Window]` y `[Docking]` del `.ini` de ImGui y que paneles estan abiertos). Se cargan entre frames (`ImGui::LoadIniSettingsFromMemory`).
- **Escala de la interfaz** (*Editar > Preferencias > Interfaz*, 50 % a 300 % sobre la del monitor): letras (`style.FontScaleMain`) y espacios (`ScaleAllSizes` sobre el estilo del tema guardado al empezar).
- **Atajos configurables** (*Editar > Preferencias > Atajos* y `EditorShortcuts.ini`): 28 acciones (guardar, deshacer, Play, herramientas, gizmos, enfocar, claves, borrar/duplicar/copiar/pegar/renombrar, ajustes, bajar al suelo, manual); clic y pulsar la combinacion, *Sin atajo*, *Solo modificadores* (para los que se mantienen), *El de siempre*, *Restablecer todos*, aviso de atajos repetidos; los menus muestran el atajo puesto. El archivo es texto (`accion = Ctrl+Mayus+S`, con las de siempre comentadas); lo que no se entiende se ignora con un aviso en la Consola.
- Pruebas: `CramionEditorUxTests` (nueva, etiquetas `rapidos` y `editor`): rectangulos y proyeccion de cajas, combinar la seleccion, vertice mas cercano, apoyar en superficie, rayos contra cajas y triangulos, bajar al suelo (tambien hundido en un terreno o enterrado del todo), modelo de la Consola (contadores, filtros, agrupado, poda), referencias de una linea, parser y mundo del filtro de la Jerarquia (con su cache), parser y archivo de atajos, preferencias y disposiciones.

## Archivos tocados

Nuevos (todo en `CramionEditor/`, entran solos en el editor por el `GLOB` de `src/*.cpp`):
- `src/SceneSelectMath.h/.cpp`: matematica del recuadro y de los ajustes, sin ImGui (`cramion::editor::select`).
- `src/ConsoleModel.h/.cpp`: modelo de la Consola (lineas, contadores, filtro, grupos, filas), plegado para buscar, hora y referencias de una linea (`console`).
- `src/HierarchyFilter.h/.cpp`: parser del buscador y filtro con cache sobre un `ecs::World` (`hierarchy`).
- `src/EditorShortcuts.h/.cpp`: atajos (acordes, nombres de teclas, acciones, mapa, leer/escribir texto, `pressed`/`held`/`capture`) (`shortcuts`).
- `src/EditorPreferences.h/.cpp`: preferencias (texto clave=valor), filtrar el `.ini` de ImGui y archivos de disposicion (`prefs`).
- `src/EditorUxState.h`: estado comun (recuadro, ajustes, Consola, Preferencias).
- `src/EditorSceneTools.cpp`: recuadro, ajuste a vertice y a superficie, bajar al suelo, rayo por la escena y filas del filtro de la Jerarquia.
- `src/EditorConsole.cpp`: la Consola nueva e ir al objeto.
- `src/EditorPreferencesWindow.cpp`: disco de preferencias, disposiciones y atajos; ventana de Preferencias; menu de disposiciones; escala y disposicion entre frames.
- `tests/EditorUxTests.cpp`: la suite.
- `NOTAS-V3-editorux.md` (este archivo).

Modificados (cambios localizados; lo nuevo al final de cada struct/clase):
- `CramionEditor/CMakeLists.txt`: ejecutable `CramionEditorUxTests` (tras `CramionAndroidBuildTests`).
- `cmake/CramionTests.cmake`: `cramion_test(CramionEditorUxTests LABELS rapidos editor)`.
- `CramionEditor/src/EditorApp.h` (compartido): declaracion adelantada de `EditorUxState` y, al final de la clase, `ux_` y los metodos nuevos.
- `CramionEditor/src/EditorApp.cpp` (compartido): `drawConsole` llama a `drawConsoleContents` (el cuerpo de antes se fue); atajos globales y del menu por `shortcuts::` (los menus muestran el atajo puesto); *Editar > Bajar al suelo* y *Preferencias...*; *Ventana > Disposiciones*; `drawPreferencesWindow()`.
- `CramionEditor/src/EditorSceneView.cpp`: sin gizmo con `V`; `handleSceneSelectTools` antes del picking (y `!tool_click`); atajos de la vista por `shortcuts::` (+ bajar al suelo); `applySurfaceSnap` tras `ImGuizmo::Manipulate`.
- `CramionEditor/src/EditorHierarchy.cpp`: el filtro por `hierarchyFilterRows()` (fuera `lower()`), atajos por `shortcuts::`, pista del buscador.
- `CramionEditor/src/EditorCinematics.cpp`: `applyWindowRequests()` llama primero a `applyInterfaceRequests()`.
- `CramionEditor/src/EditorLog.h/.cpp`: `Entry::time_ms` (al final), `total()` atomico, `clears()` (nuevo, al final).
- Manual (`docs-src`, sin regenerar `docs/manual`): `pages/editor-escena.html` (recuadro, ajustes, bajar al suelo), `pages/editor-jerarquia.html` (buscar y filtrar), `pages/editor-interfaz.html` (disposiciones, Preferencias, escala, menus, Consola), `pages/editor-ventanas.html` (Consola), `pages/atajos.html` (atajos nuevos y *Cambiar los atajos*), `pages.json` (descripciones de esas cinco paginas).

## CVars

Ninguna. Lo nuevo son preferencias del editor de este PC (no del proyecto ni del juego), en
`%LOCALAPPDATA%/Cramion/Settings/EditorPreferences.ini` (*Editar > Preferencias*):

| Clave | Por defecto | Que |
|---|---|---|
| `EscalaInterfaz` | `1.00` | escala de la interfaz (0,5 a 3) |
| `Recuadro` | `1` | seleccion por recuadro (0 = arrastrar no hace nada, como antes) |
| `RecuadroModo` | `0` | 0 toca, 1 entero dentro, 2 segun la direccion |
| `RecuadroRaiz` | `1` | la raiz de lo tocado (0 = la pieza) |
| `AjusteVerticeRadio` | `24` | radio del ajuste a vertice en px (4 a 200) |
| `ConsolaHora`, `ConsolaInfo`, `ConsolaAvisos`, `ConsolaErrores` | `1` | hora y niveles visibles |
| `ConsolaAgrupar` | `0` | agrupar repetidas |

Atajos: `EditorShortcuts.ini` (`accion = atajo`; ids estables como `vista.mover`, `ajuste.superficie`,
`objeto.bajar_al_suelo`). Disposiciones: `Layouts/<nombre>.ini`.

## API

Sin cambios en la API de scripts, el SDK (`Api.gen.h` sin regenerar: no hace falta) ni el formato de nada que se
guarde en un proyecto. C++ interno del editor (para quien siga): `select::` (`projectBox`, `boxHit`, `combine`,
`nearestVertex`, `restOnSurface`, `dropRayOrigins`, `dropOffset`, `sunkTerrainSupport`, `rayBox`, `rayTriangles`), `console::Model`,
`console::findReferences`, `hierarchy::parse/matches/Filter`, `shortcuts::Map/pressed/held/label/capture`,
`prefs::parse/format/layoutSections/layoutFile/layoutWindows`, `EditorLog::total()/clears()/Entry::time_ms`.

## Pruebas y resultados

Suite nueva **`CramionEditorUxTests`** (`CramionEditor/tests/EditorUxTests.cpp`, registrada en
`cmake/CramionTests.cmake` con las etiquetas `rapidos` y `editor`; sin GPU ni ventana). Enlaza solo la logica
(`SceneSelectMath`, `ConsoleModel`, `HierarchyFilter`, `EditorShortcuts`, `EditorPreferences`) con `Cramion::Core` e
`cramion_imgui` (sin contexto de ImGui).

| Seccion | Comprobaciones | Que |
|---|---|---|
| Recuadro: rectangulos y proyeccion | 22 | esquinas en cualquier orden, tocar / contener / punto, proyectar (ejes de la pantalla, detras de la camara, la matriz del objeto, caja que cruza el plano cercano sin infinitos), tocar o contener y segun la direccion |
| Recuadro: combinar con la seleccion | 9 | sustituir, sumar (Mayus) y alternar (Ctrl, Ctrl+Mayus) sin repetidos ni invalidos y en orden; recuadro vacio |
| Ajustes: vertice, superficie y suelo | 33 | vertice mas cercano (radio, paso del vertice, matriz del objeto, mallas enormes: uno de cada N), apoyar una caja (suelo, pared, techo, normal sin normalizar o nula), origenes de los rayos de bajar al suelo (desde la mitad: la taza sobre la mesa no cuenta; esquinas metidas) y el desplazamiento (el suelo mas alto, hundida sube, sin suelo no se mueve), terrenos (hundida en parte: su superficie; enterrada del todo: no cuenta), rayo contra caja (escalada, girada, desde dentro, al lado, detras) y contra triangulos (dos caras con la normal hacia el rayo, fuera, paralelo, detras, rampa) |
| Consola: filtro, agrupado y contadores | 18 | plegar mayusculas y tildes, contadores al anadir, filtro por nivel y por texto, agrupar (texto y nivel) con su contador y la hora de la ultima, capacidad (fuera las viejas, contadores al dia), limpiar sin volver a pedir lo leido, hora local |
| Consola: lo que nombra una linea | 8 | nombre entre parentesis o comillas, archivo y linea, grafo de Visual Script, `.h`/`.hpp` (y `.html` no es un script), UUID, un numero entre parentesis no es un nombre, sin referencias |
| Jerarquia: leer el filtro | 16 | terminos, `t:` `l:` `p:` (solo: cualquier prefab), `-` niega, comillas, plegado, todos los terminos a la vez, capa por numero o nombre |
| Jerarquia: filtro sobre un mundo y su cache | 16 | componente por tipo y por etiqueta (`t:light`, `t:luz`), ayudantes ocultos fuera, capa, prefab por nombre, negados en el orden de la Jerarquia, la cache (sin cambios no se rehace; con otra estructura o texto si; renombrar solo, al refrescar o forzado) |
| Atajos: leer y escribir | 39 | acordes en espanol e ingles, en cualquier orden y sin tildes (`Ctrl+Mayus+S`, `Supr`/`Delete`, `Fin`/`End`, `F2`, `Num+`, simbolos, `Ninguno`), ida y vuelta de todos los nombres, las de siempre sin choques, el archivo (lineas malas con su numero, solo modificadores solo en las de mantener, ida y vuelta, las de siempre comentadas), conflictos, la tabla de acciones (orden, grupos seguidos, ids unicos, atajos de siempre validos) |
| Preferencias y disposiciones | 14 | escribir y volver a leer, apagar el recuadro, numeros recortados a su rango, lo mal escrito por defecto, nombres de disposicion saneados (caracteres prohibidos, puntos al final, largo sin partir una letra), el `.ini` filtrado (ventanas y acoplado si; preferencias y tablas no) y las ventanas abiertas |

Resultados (Windows, Release, `bajo.sh`):

```
$ CramionEditorUxTests.exe
175 comprobaciones, 0 fallos
$ ctest -R "^CramionEditorUxTests$"
1/1 Test #71: CramionEditorUxTests .............   Passed    0.40 sec
100% tests passed out of 1   (etiquetas: editor, rapidos)
```

Compilado: `compila.sh build-rm CramionEditorUxTests CramionEditor -- -k 0` (el editor enlaza; el unico aviso del
paso es uno de antes en `EditorApp.cpp`, `ImportJob` sin `old_materials`). Manual: etiquetas equilibradas y enlaces
(`#ajustes`, `#buscar`, `#disposiciones`, `#preferencias`, `#configurar`) comprobados con un script; `build_manual.py`
sin ejecutar (no se regenera `docs/manual` en esta tanda). No se ha abierto el editor ni ninguna ventana.

## Pendiente y por que

- **Ver todo en el editor** (GPU, raton y teclado): prohibido abrirlo en esta tanda. Ver la lista de abajo.
- **Ir al objeto exacto que escribio una linea**: el log no sabe que entidad la escribio (`Debug::log` y los errores de los scripts llegan como texto por `std::cout`). Se buscan UUID, nombres entre comillas o parentesis (`Clase (Objeto)` de los errores de scripts) y scripts nombrados. Llevar la entidad con cada linea tocaria `Script.h`, `CoreApi.cpp` y el camino de los mensajes (compartidos con otros bloques): para la integracion o una tanda posterior.
- **Atajos de las herramientas** (pinceles, terreno, Animator, grafos, editor de codigo, Proyecto, `P` de la navmesh): siguen fijos. Los configurables son los generales, los de la vista Escena y los de la Jerarquia.
- **Disposiciones**: guardan la colocacion de los paneles de ImGui y la visibilidad de los 10 paneles principales (Jerarquia, Inspector, Proyecto, Estadisticas, Consola, Configuracion grafica, Fisica, Juego, Cinematica, Animacion); las demas ventanas de herramientas quedan como esten.
- **Escala de la interfaz**: los anchos fijos en pixeles de algunos paneles del editor (barras, columnas) no escalan; las letras y los espacios del estilo si.
- **Ajuste a superficie** solo mueve (no gira la seleccion para alinearla con la normal). Con una malla de mas de 300 000 triangulos usa su caja.
- **Bajar al suelo** con un objeto hundido mas de la mitad en una malla gruesa y cerrada (no un terreno) puede bajar hasta la cara de abajo de esa malla: el rayo empieza dentro de ella.
- **Recuadro**: los terrenos y los sprites/tilemaps 2D (no son actores de la escena; el 2D tiene su propio picking) no entran; se eligen con clic como siempre. Con la Escena en una ventana suelta (sin acoplar), arrastrar en ella mueve la ventana, como antes: el recuadro solo va con la Escena acoplada (lo normal).
- **Ajuste a vertice en mallas con esqueleto**: usa los vertices de la pose de reposo.

## Riesgos

- **Atajos con modificadores exactos**: ahora `W` solo es `W` (antes `Mayus+W` tambien cambiaba de herramienta, `Ctrl+Mayus+Z` deshacia, `Mayus+Supr` borraba y `Mayus+Z` cambiaba el pivote). Es lo que permite asignar `Mayus+X` y `X` a cosas distintas; si molesta, se reasigna en Preferencias.
- **Arrastrar con el boton izquierdo en un sitio libre de la Escena** ahora dibuja el recuadro y cambia la seleccion al soltar (antes no hacia nada). Se apaga en Preferencias (`Recuadro=0`). No empieza sobre el gizmo, las asas, los botones de la vista, con `Alt`, volando, estampando, pintando, en modelado ni con la herramienta de terreno.
- **Cargar una disposicion en marcha** (`LoadIniSettingsFromMemory` entre frames con docking): ImGui lo admite pero se usa menos que al arrancar. Si el archivo no trae el dockspace de la Escena, se rehace el diseno de siempre.
- **Escala**: se parte del estilo que deja `ImGuiLayer::applyStyle` al empezar (guardado la primera vez); si algo cambiara el estilo de ImGui despues, la escala lo pisaria (hoy nada lo hace).
- **Coste**: con `V` pulsada se proyectan los vertices de la seleccion cada frame y, arrastrando, los de las mallas cerca del raton (descarte por esfera; como mucho 200 000 por malla). El ajuste a superficie lanza un rayo por frame contra los triangulos de las mallas cuya caja toca el rayo (hasta 300 000 por malla).
- **La Consola** guarda 5 000 lineas (el EditorLog, 4 000); los contadores son de lo que hay en ella.
- **Jerarquia filtrada**: un cambio de nombre o de capa tarda hasta 1 s en verse en la lista filtrada (lo demas, al momento).

## Probar a mano en el editor (GPU)

1. Vista Escena: arrastrar desde un sitio libre dibuja el recuadro; al soltar elige lo tocado (raices). Con `Mayus` suma, con `Ctrl` alterna, `Esc` cancela. Un clic sin arrastrar sigue eligiendo como siempre (y bajando por la jerarquia al repetirlo). Arrastrar sobre el gizmo, una asa de luz/collider o el gizmo de navegacion no dibuja recuadro.
2. Preferencias > Vista de Escena: *entero dentro*, *segun la direccion* (verde a la izquierda, azul a la derecha), *la pieza* y apagar el recuadro.
3. Luces/camaras: con los gizmos a la vista entran por su icono; con `G` (ocultos), no.
4. `V` con un cubo elegido: el cuadrado amarillo sigue al vertice mas cercano; arrastrar desde el hasta el vertice de otro cubo los junta exacto (circulo verde); soltar y `Ctrl+Z` lo deshace en un paso. Con `V` el clic no cambia la seleccion.
5. Gizmo de mover + `Ctrl+Mayus` arrastrando sobre un terreno, una pared y el vacio (plano y = 0): la caja se apoya por la cara correcta; soltar las teclas devuelve el gizmo normal; un paso de deshacer.
6. `Fin` con objetos flotando, hundidos en parte en el terreno (suben), del todo bajo el con un suelo debajo (bajan a ese suelo), sobre una mesa (y con una taza encima de la seleccion) y sobre nada: bajan/suben a lo correcto; `Ctrl+Z`.
7. Consola: hora, contadores al llegar lineas, ocultar niveles, *Agrupar* (lineas repetidas con su numero), buscar con tildes y mayusculas, doble clic en un error de script `Clase (Objeto)` elige y enfoca el objeto, clic derecho > copiar; rendimiento con miles de lineas y un filtro puesto.
8. Jerarquia: `t:luz`, `l:0`, `p:`, `-t:Camera`, `"dos palabras"`; renombrar con el filtro puesto (aparece en <= 1 s); crear/borrar objetos con el filtro puesto.
9. Ventana > Disposiciones: guardar una, mover y cerrar paneles, cargarla (vuelven y se reabren), sustituir, borrar; reiniciar el editor y cargarla.
10. Preferencias > Interfaz: 75 %, 125 %, 200 % (letras nitidas, espacios proporcionados, el menu y los paneles usables) y volver al 100 %; reiniciar el editor (se aplica al empezar).
11. Preferencias > Atajos: cambiar *Herramienta: mover* a `M` (el menu y la vista lo usan; `W` ya no), dos acciones con el mismo atajo (aviso rojo), *Sin atajo*, *Solo modificadores* en el ajuste a superficie, *Restablecer todos*, editar `EditorShortcuts.ini` a mano con una linea mala y *Volver a leer el archivo* (aviso en la Consola y en la pestana).
12. Pestanas Prefab, Blueprint y grafos: `Ctrl+S` guarda lo de siempre en cada una; `Ctrl+Z` del Event Graph sigue siendo del grafo.
