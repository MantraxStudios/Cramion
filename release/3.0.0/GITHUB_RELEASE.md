# Cramion 3.0.0

**Corrutinas en los scripts, mezclador de audio, animación de juego completa y red con RPC.** Además llegan una interfaz de juego mucho más completa, la NavMesh horneada, las capas de render, el arma en primera persona, la salida HDR y las sondas de reflexión con caja. La 3.0 junta lo que se preparó para la 2.8, que no salió por separado, con lo nuevo de la 3.0. Lo nuevo viene apagado o con el valor de siempre, así que tus escenas, prefabs y juegos cargan igual; lo que sí cambia está al final, en *Cambios a tener en cuenta*.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `82ed6ffc710e1e8e8d0e668e684a15a70b110783f82e4f051b1f1a7ef5c6f125`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### Scripts
- **Corrutinas y temporizadores como en Unity**: `startCoroutine`, `waitSeconds`, `waitFrames`, `waitUntil`, `invoke` e `invokeRepeating` en C++, y los nodos *Wait Frames*, *Wait Until* y *Delay (tiempo real)* en Visual Scripts y Blueprints.
- **`Time.timeScale`** para la cámara lenta y la pausa: lo siguen la física, la animación, las partículas, los efectos y el resto del motor.
- **Orden de ejecución estable** (como el Script Execution Order de Unity), también para Visual Scripts y Blueprints, con su tabla en la Configuración del motor.
- **Dibujo de depuración**: `Debug.drawLine`, `drawRay`, `drawSphere`, `drawBox`, `drawArrow` y `drawText`, en el Play del editor y, si quieres, en el juego.
- **Macros de Visual Scripting y Blueprints con estado por llamada** (Do Once, Gate, Do N, Flip Flop...), como en Unreal.

### Audio
- **Mezclador como el AudioMixer de Unity**: buses del proyecto con volumen, solo, envíos y efectos (paso alto y bajo, compresor, reverb, limitador), ducking e instantáneas.
- Ventana **Mezclador de audio** con vúmetros.

### Física
- **Consultas con forma**: `boxCast`, `capsuleCast`, `sphereCastAll`, `boxCastAll`, `capsuleCastAll` y `overlapCapsule`.
- **Juntas** fija, bisagra, corredera, distancia, muelle y configurable (6DOF), con límites, motores, drives por eje, giro libre, rotura, gizmos con asas y red.

### Animación
- **Capas en el Animator** con máscara de huesos (`.crmask`) y aditivas, con el estado en vivo de cada capa en la ventana Animator.
- **Root motion** (Transform, Character Controller, Rigidbody o script) y **eventos, curvas y secciones** en los clips, con su editor de curvas.
- **Montages**: un clip puntual (un golpe, una recarga) encima de lo que esté sonando.
- **Formas de mezcla** (morph targets) de FBX y glTF dibujadas en la GPU, con sus pesos en el Inspector, desde C++ y en las animaciones.
- **ufbx** como cargador de FBX opcional (`asset.fbx.Loader`): lee archivos que assimp rechaza.

### Render
- **Capas de render** y *Culling Mask* en cámaras, sombras (también por rayos) y sondas, en todo lo que se dibuja.
- **Arma en primera persona** que no atraviesa paredes, con su propio campo de visión, sombra opcional y también en VR.
- **Contornos de juego** (componente Outline) para resaltar enemigos, aliados y objetos.
- **DLSS con máscara reactiva**: menos estela en partículas, transparentes y reflejos.
- **Salida HDR10 y scRGB**, **NVIDIA Reflex** y **AMD Anti-Lag 2**, y **LUT de color `.cube`** en el PostProcessing.
- **Sondas de reflexión con caja** para los interiores (como las Reflection Probe de Unity), también en el móvil.
- **GTAO** (XeGTAO) con normales dobladas y oclusión especular.
- **Transparentes**: niebla y luz volumétrica en partículas, VFX, sprites, vidrio y agua, el humo detrás del vidrio en su sitio y OIT opcional.
- **Color de vértice** de FBX, glTF y OBJ, y **datos por instancia** también en `vertex()` y en el Shader Graph.
- **Terreno** con agujeros para cuevas y túneles, capas triplanares y mezcla por altura.
- **Lightmaps sin esperas** y menos paradas de la GPU al cambiar las sombras locales, la resolución o el filtrado de texturas.

### Interfaz del juego
- **Giro y escala** en el RectTransform, **navegación con teclado y mando**, **rellenos** (también radiales) y **máscaras con forma** (elipse o sprite).
- **Texto** con iconos, enlaces y tamaño automático, **grupos** (`UICanvasGroup`) y **tweens** (`Tween.move`, `scale`, `alpha`...).
- Más eventos del puntero en `UIEventTrigger` (cualquier botón, pulsar y soltar).

### Navegación
- **NavMesh horneada** y guardada con la escena (`.crnav`): solo se rehace lo que cambia.
- **Enlaces** (saltos, escaleras), **áreas con coste** y **tipos de agente**, también desde los scripts y el MCP.

### Red
- **RPC por objeto**, validados por el servidor, y **mensajes no fiables y secuenciados**.
- **Replicación por deltas** con presupuesto y prioridad (opcional: `net.Replication`).
- **Jugar en red** desde el editor: Play abre el servidor y de 1 a 8 jugadores.
- **Informes de cierre del servidor dedicado**, como los del editor y el juego.

### Prefabs y assets
- **Prefabs anidados y variantes**: aplicar y revertir cada cambio por separado (también los de estructura) y cambiar la base de una variante.
- **Grafo de dependencias**: *Buscar referencias*, borrado seguro y *Exportar solo lo usado*.
- Al abrir el proyecto, la Consola cuenta lo que cambió con el editor cerrado, y se recargan en caliente más tipos (sprites, tilesets, imágenes de la UI, capas del terreno y cielos HDR).

### Editor
- **Selección por recuadro**, **ajuste a vértice y a superficie** y **Bajar al suelo**.
- **Consola nueva** (hora, filtros por nivel, repetidos agrupados, ir al objeto) y **filtro de la Jerarquía** con prefijos.
- **Disposiciones con nombre**, **escala de la interfaz** y **atajos configurables**.

### Seguridad
- **Actualizaciones solo por HTTPS**, con el SHA-256 obligatorio y la firma Ed25519 comprobada cuando la versión la trae.
- **El código C++ de un paquete de la Store no se compila sin tu permiso**: el Package Manager te enseña sus archivos y quién lo publicó.
- **Los juegos exportados comprueban sus assets al arrancar** y reparan lo que falte o haya cambiado.

### Android
- **Presupuesto de RAM** de los modelos y avisos de memoria baja atendidos al momento.
- **Informes de cierre** completos, que se envían solo con el permiso del jugador.
- **Texturas ASTC/ETC2** (opcionales) y **vibración del mando**.

### Mundo de bloques (lo hecho para Horizonz 1.0.31)
- **Generador Aventura** con océanos, naturaleza, ciudades grandes y aldeas en ladera, lianas y ramas, terreno lejano, rieles y luces de bloque.
- **Entradas de cueva** que se recorren andando (`cave_entrances`) e **ids de bloque de 16 bits** (más de 255 bloques).

## Arreglos
- **El banner del arranque del juego llena la ventana**: ya no se ven franjas azuladas al maximizar ni en pantallas que no son 16:9.
- **El juego ya no se queda congelado si la GPU se atasca**: avisa y se puede volver a abrir.
- **Los destellos del sol ya no se encienden encima de los bloques** que lo tapan.
- **Ya no se corta el final de los sonidos** (miniaudio 0.11.26).
- **Paquetes de la Store**: un servidor malo ya no puede escribir fuera de la caché con un nombre o una versión con `../`.
- **Instalar un paquete y abrir otro proyecto** ya no lo instala en el proyecto equivocado.
- **MCP `delete_file`**: `"."` o `"Assets/"` ya no borran la carpeta `Assets` entera.
- **Archivos dañados**: un `.crpack`, `.datapack` o `.crdata` estropeado ya no cierra el juego.
- **Cierre al cargar la escena** en el juego exportado (la medida de la RAM chocaba con el hilo que lee los modelos).

## Cambios a tener en cuenta
- **Atajos con los modificadores exactos**: `Mayus+W`, `Ctrl+Mayus+Z`, `Mayus+Supr` y `Mayus+Z` ya no hacen lo mismo que sin `Mayus` (cambiar de herramienta, deshacer, borrar y cambiar el pivote). Se reasignan en *Editar > Preferencias > Atajos*.
- **Arrastrar en un sitio libre de la vista Escena** dibuja un recuadro de selección. Se apaga en *Editar > Preferencias > Vista de Escena*.
- **Orden de los scripts de C++ estable**: prioridad de la clase y, a igual prioridad, orden de creación. `script.cpp.StableOrder = false` vuelve al de antes.
- **Macros de Visual Scripting y Blueprints**: Do Once, Gate y compañía guardan su estado por llamada. `script.vs.MacroStatePerCall 0` vuelve a lo de antes.
- **Formas de mezcla encendidas por defecto**: un modelo importado con una versión anterior no las trae hasta reimportarlo.
- **Paquetes con código C++**: su código no se compila sin permiso; por MCP, `package_install` necesita `"allow_cpp": true`.
- **Juegos exportados**: al arrancar comprueban sus assets (`verify_assets=none` en `game.ini` lo apaga). La carpeta descomprimida por una versión anterior se descomprime entera una vez.
- **Android**: las partidas y los ajustes ya no van a la copia de seguridad de Google (casilla *Copia de seguridad de los datos* en la configuración de compilación).
- **Mandos HID genéricos encendidos en Windows**: si un volante o una palanca da ejes descentrados, `CRAMION_GAMEPAD_HID_GENERIC=0` los apaga.
- **Lightmaps**: al abrir una escena o volver a hornear pueden faltar uno o dos frames de lightmaps. `CRAMION_LIGHTMAP_SYNC=1` vuelve a la subida con espera.
- **Red**: un cliente 2.7 sigue entrando en un servidor 3.0, pero no recibe RPC.
- **Shader Graph**: un grafo con el nodo *Voronoi* cambia de dibujo (otras celdas) la próxima vez que se guarda.
- **Terreno con agujeros**: se guarda en un formato que las versiones anteriores no abren (sin agujeros, el de siempre).
- **Banner del arranque**: los juegos exportados abren con el nuevo «Game powered by Cramion», que llena la ventana (fuera de 16:9 se recorta un poco por los bordes).
- **Mundos de bloques** (generador Aventura): con la misma semilla, lo que se genera ahora cambia (océanos, ciudades, entradas de cueva...); lo ya guardado no. Lo que se guarda con la 3.0 no lo lee bien una versión anterior.
- **Android, calidad inicial *Baja*** (la de por defecto en *Perfil móvil*): sin sombras del sol e iluminación ligera; vuelven con *Media* o más. *Baja* y *Media* escalan con FSR 1 (67 % y 75 %) en vez de TAA.
- **Android, memoria baja**: con los avisos del sistema se sueltan modelos, texturas y sonidos sin usar (`memory.TrimOnPressure 0` lo apaga).
- **SDK de C++**: `cramion::Terrain` y `cramion::Tween` son nuevos; un tipo tuyo con ese nombre y `using namespace cramion;` choca al compilar.
- **Dominio nuevo**: la web, la Store y los enlaces del motor pasan a **cramion.faset.lat**.
- **Linux**: esta versión sale solo para Windows. El paquete de Linux llegará aparte.

El detalle completo está en `CHANGELOG.md`.
