# Cambios

## 4.3.0

**El mar por dentro y la lluvia, como tienen que ser.** Los proyectos de la 4.2 se abren igual.

### Agua
- **Dentro del agua hay luz.** Las linternas y los faroles alumbran el agua, se ve su haz, y la luz se pierde según lo que recorre.
- **Desde lo hondo ya no se ve siempre la superficie**: de lejos solo queda una claridad, y el sol deja de verse como un foco.
- **Lo medio hundido ya no se ve blanquecino** con el trazado de rayos: los rayos cuentan el agua del mar y de los lagos.
- Con nubes, el agua de debajo y su superficie ya no se separan en una raya recta, y con tormenta no hay rayos de sol.

### Lluvia
- **No atraviesa techos.** El mapa de lo que tapa la lluvia sigue a la cámara, se rehace mientras llueve y cuenta el suelo y los objetos rígidos que se mueven. Con viento, entra por un lado del alero y deja seco el otro.
- **Ni el agua.** Las gotas acaban en la superficie, salpican y la pican con ondas. Debajo no llueve, y el fondo del mar y de los lagos no tiene charcos.
- **Gotean los bordes** de tejados, puentes y toldos.
- **La pantalla se moja.** A la intemperie caen gotas en la lente, que doblan la imagen y resbalan; bajo techo se seca. Viene activada.
- Una gota que pasaba pegada a la cámara ya no sale como una raya blanca gruesa.

### Cambios a tener en cuenta
- **Para quitar las gotas de la pantalla**: *Lente > Lluvia en la pantalla* (`rain_on_lens`, y la cantidad en `rain_on_lens_amount`), o `render.RainOnLens` para todo el juego.
- **Vuelve a exportar tu juego** para que lleve lo nuevo.
- **Todavía no**: los árboles de la vegetación no resguardan de la lluvia, los haces de luz bajo el agua no tienen sombras, los ríos no cuentan en el trazado de rayos, y con DLSS algunos bordes bajo el agua se ven algo dentados.

## 4.2.0

**Mucho más rápido en mundos con muchos objetos, y juegos que abren en segundos.** Los proyectos de la 4.1 se abren igual. Las cifras son de un Ryzen 7 5700X con una RTX 4060 Ti, con la misma escena en las dos versiones.

### Más FPS
- **Lo que no cambia ya no se rehace en cada frame.** La lista de objetos y sus dibujos se conservan, y a la GPU se copia solo lo que se mueve. Una ciudad de 30.000 objetos pasa de unos 40 a unos 150 FPS.
- **Los dibujos se graban entre varios hilos**, los de la geometría y los de las sombras del sol.
- **Niveles de detalle para objetos rígidos**: edificios, coches y muebles se simplifican a lo lejos conservando la silueta, sin abrir grietas entre piezas.
- **Las sombras del sol** de lo que se mueve van encima de las guardadas, y las lejanas se rehacen a trozos, sin tirones.
- **El agua solo se calcula cuando se ve**, y la luz indirecta, las nubes y el aire volumétrico cuestan menos.

### Carga
- **Un juego grande abre en unos 4 segundos en lugar de 20** a partir de la segunda vez (TITAN OF FURY, 31.000 objetos y 7 GB).
- **El paquete lleva hecho lo que antes se calculaba al abrir**: niveles de detalle, grupos de triángulos, shaders de los materiales y el índice de assets.
- **Los shaders del motor se compilan en varios hilos**, y con *Extraer* el paquete se descomprime a la vez.
- **Archivos que leen los scripts** (`pack_loose`): si tus scripts abren archivos por su cuenta, apúntalos en la configuración de compilación. El juego saca a disco solo esos y lee el resto del paquete.
- **Al actualizar un juego** solo se descomprime lo que cambió.
- **World Partition** empieza con lo que hay cerca de la cámara; lo demás se prepara mientras se juega.

### Cambios a tener en cuenta
- **La primera vez que abres un proyecto** se calculan sus niveles de detalle en segundo plano. Mientras terminan, los FPS son más bajos.
- **Con path tracing en tiempo real los FPS casi no cambian**: ahí manda la gráfica. Sí mejora la carga.
- **Vuelve a exportar tu juego** para que el paquete lleve lo nuevo.
- Cada mejora del renderizador se puede apagar para comparar (`render.PersistentActors`, `render.ParallelRecording`, `render.MovingShadows`...). Ver *Insights* en el manual.

## 4.1.0

**Agua, lluvia, líquidos y golpes de espada que se mueven como los de verdad, y un coche para conducir.** Los proyectos de la 4.0 se abren igual. Incluye los arreglos de la 4.0.1, que no se publicó aparte.

### Agua
- **La espuma ya no se estira ni deja rastro.** El agua no decía a DLSS, FSR, TAA ni al desenfoque de movimiento cuánto se había movido cada punto, y ellos arrastraban la espuma del cuadro anterior. Ahora escribe su propio movimiento.
- **Espuma con otra forma**: una red de huecos redondos que se abre y se deshace, en lugar de hilos retorcidos. No se estira en la arena ni en el rodillo de la ola.

### Lluvia
- **Gotas del tamaño y la velocidad de las reales**: finas, casi invisibles de frente y marcadas a contraluz.
- **Las farolas y los focos alumbran la lluvia que tienen cerca** (las 12 luces más próximas).
- **Cortinas de agua a lo lejos**, que mueve el viento, y salpicaduras pequeñas que se quedan donde cae la gota.

### Estela de arma
- **Componente nuevo, *Estela de arma* (`WeaponTrail`)**: el corte que deja una espada en el aire. Se pone en el arma, se marcan la base y la punta de la hoja y se enciende solo cuando va rápida: no hay que tocar las animaciones.
- **Sigue el giro exacto de la hoja**, sin esquinas aunque el juego dé un tirón, y dobla la imagen de detrás.
- **Cuatro estilos**: Acero, Energía, Fuego y Hielo, con color, intensidad, opacidad, duración, velocidad mínima y distorsión.

### Líquidos
- **Superficie nueva**: el líquido moja y se pega a lo que toca, deja sombra de su color y cáusticas, y hace espuma, burbujas y rocío solo donde golpea.
- **Cada líquido, con su luz**: la lava tiene costra y grietas que brillan, el barro es espeso y la sangre, oscura.
- **Ajustes nuevos en `FluidWorld`**: `foam`, `caustics` y `wetness` (lo que tarda en secarse lo mojado); y en el líquido personalizado, turbidez, índice de refracción y rugosidad.

### Plantillas
- **Coche hiperrealista**: un deportivo en un estudio de fotografía y en una carretera de costa. Ocho pinturas, tres llantas, cuatro cámaras para conducir, recorrido, modo foto, hora del día y path tracing en tiempo real. El modelo es CC BY 4.0: su autor tiene que salir en los créditos del juego (`Assets/CREDITOS.txt`).
- **Acción en tercera persona**: el óxido de los contenedores ya no se repite. Cada uno tiene el suyo (en el modo compatible, el de los móviles, sigue como antes: no admite shaders propios).

### Cambios a tener en cuenta
- **La lluvia, la espuma del agua y los líquidos cambian de aspecto** en las escenas que ya tienes. No hay que tocar nada.
- **La lluvia cuesta algo más**: de 0,034 a 0,051 ms de GPU en la escena de prueba (RTX 4060 Ti).

## 4.0.1

**Arreglos para publicar juegos.** No cambia ningún formato: un proyecto de la 4.0.0 se abre igual.

### Al exportar
- **Se puede exportar sin el código fuente de los scripts.** Hasta ahora los `.cpp` y `.h` de `Assets` viajaban dentro del juego y cualquiera que lo tuviera podía leerlos; además, la DLL de los scripts llevaba las rutas del PC donde se exportó. Sin marcar *Incluir el código fuente de los scripts* (configuración de compilación), el juego lleva solo los scripts compilados: sin fuentes, sin símbolos y sin rutas. Viene marcado, como siempre, porque un servidor dedicado de Linux los compila al arrancar. Si no es tu caso, desmárcalo antes de publicar; al exportar, el resumen lo avisa.
- **`__FILE__` es relativo en ese modo** (`Assets/Scripts/Jugador.cpp`). Un script que busque archivos junto a `__FILE__` deja de encontrarlos también en tu PC, como ya pasaba en el de cualquier jugador: así el fallo se ve antes de publicar.

### Arreglos
- **El juego ya no se cierra en los primeros segundos por culpa de un shader.** Un `.crshader` se compila en segundo plano la primera vez que se usa. Si acababa con sus personajes ya en marcha, al rehacer el material el modelo perdía los clips `.cranim` que se le habían añadido, y el Animator los seguía pidiendo por su número: se leía fuera de la lista. Según el PC salía otra animación, el personaje se quedaba quieto o el juego se cerraba. Pasaba desde la 2.6.3. Ahora el modelo conserva sus clips, y si alguno falta se vuelve a pedir.
- **Los bosques cuestan un tercio menos con el trazado de rayos.** En las RTX con reordenación de rayos (serie 40 en adelante) el mapa de opacidad de las hojas no se llegaba a usar, y cada hoja que tocaba un rayo pasaba por un shader. Ahora decide la gráfica. Con 670 000 árboles en la escena y el trazado completo en tiempo real, de 12,7 a 8,7 ms (RTX 4060 Ti, 1920 × 1061).
- **El borde mojado de las caletas y las charcas ya no sale a triángulos.** En las orillas sin olas, cada triángulo del terreno decidía por su cuenta si estaba mojado, según hacia dónde se inclinaba: unos salían oscuros y el de al lado, seco. Ahora lo decide el mapa suave del fondo: una franja seguida, con el borde en lenguas, y más estrecha donde el agua está en calma.
- **La barra de carga y las ventanas de error del juego salen en el idioma del sistema**: en español o, en los demás, en inglés. Antes un juego en inglés cargaba y avisaba en español.
- **Si el juego no cabe en el disco, lo dice.** La primera vez que se abre un juego exportado con *Extraer*, si los assets no se pueden descomprimir, el aviso cuenta cuánto espacio hace falta y en qué disco.

## 4.0.0

**Dos motores en uno: el realista, un paso más allá, y uno nuevo con el aspecto de la primera PlayStation, que se cambia con el juego en marcha.** Mallas de millones de triángulos sin preparar nada, cristales y pintura que reflejan la escena, fuego y humo con volumen, agua con el color de un río y plantillas nuevas.

### Pipeline PSX
- **La misma escena, como en una consola de 1994.** 240 líneas con los píxeles bien marcados, vértices que caen en la rejilla y tiemblan, texturas sin filtrar que se tuercen, luz por vértice, 32 768 colores con su trama y una niebla recta que tapa lo lejano. Sirve con lo que ya tienes: modelos, personajes animados, terreno, hierba, árboles, agua, mundos de bloques, partículas y shaders propios. No hay que rehacer ni un material.
- **Se cambia en marcha**, sin recargar la escena, los modelos ni las texturas, y al volver el realista queda como estaba. En el editor, con el botón de la cabecera de la vista Escena; desde un script, con `Graphics::set("pipeline", "psx")`; en la consola, con `render.Pipeline`; y por MCP, con `graphics_settings`. Ni la primera vez se para el juego: sus shaders se compilan en segundo plano y el cambio llega cuando están.
- **26 mandos para la técnica**: líneas, bits de color, trama, texturas torcidas y su tamaño, luz por vértice o caras planas, luces a la vez, sombras, niebla y un televisor de tubo con cada parte aparte. Están en *Configuración gráfica > Pipeline*, en `Graphics` (`psx_*`) y en la consola (`render.psx.*`). La interfaz del juego va siempre a la resolución de la ventana.
- **Un tope de triángulos por modelo** (`psx_triangles`). Pones 500 y un personaje de cien mil se dibuja con 500, con sus animaciones y sin tocar el archivo. Se simplifican solos en segundo plano.
- **Los fallos de verdad de la consola, si los quieres**: sin Z-buffer (los polígonos se ordenan enteros por huecos de profundidad y algunos asoman donde no deben), punto fijo en el espacio (lo cercano baila más que lo lejano) y distancia de dibujo.
- **Su propio post-procesado.** El componente PostProcessing enseña otras opciones en PSX, hechas sobre la imagen de 240 líneas: color, dos tintas, resplandor, viñeta, ruido, cinta de vídeo, entrelazado, estela, ondas, 20 o 30 imágenes por segundo, fundidos, mosaico y una niebla de cada escena. Son de cada escena y se mezclan con volúmenes, y trae ocho presets. Desde un script, `Graphics::setPost`.
- **Cuesta muy poco**: la escena que en el realista tarda 4,4 ms de GPU tarda 0,3 ms (RTX 4060 Ti, 1280 × 720). Lo que tapa la niebla no se dibuja: en un valle con cientos de miles de árboles, 1,9 ms. El realista cuesta lo mismo que antes.
- **Página nueva en el manual**: [Pipeline PSX](docs/manual/pipeline-psx.html), con un script para cambiarlo con una tecla y tres puntos de partida.

### Geometría virtualizada
- **Mallas de millones de triángulos sin preparar nada.** Cada trozo de un modelo elige su detalle por su cuenta según lo grande que se ve: fino donde lo miras de cerca y simple detrás o a lo lejos, sin grietas entre trozos y sin saltos al acercarse. Vale para mallas quietas y opacas desde 20 000 triángulos.
- **También en las sombras del sol**, con el detalle que pide cada mapa de sombras y sin las motas de luz que a veces quedaban dentro.
- **Se prepara sola en segundo plano** la primera vez y se guarda en la caché del proyecto. Mientras tanto se ve con los LODs de siempre.
- **Se puede apagar y ajustar**: `virtual_geometry` y `virtual_pixel_error` en los gráficos del proyecto, y `render.virtual.Enabled` y `render.virtual.PixelError` en la consola.
- **Dos vistas para verla por dentro**, *Geometría virtualizada: clústeres* y *niveles*, y sus números en las Estadísticas.
- **Tus LODs mandan.** Un modelo con `_LOD1`, `_LOD2`… o con los LODs en *Off* o *Manual* al importar se dibuja como antes. Igual los personajes, lo transparente, lo recortado por alfa, el modo PSX, el móvil y las gráficas sin mesh shaders.

### Fuego y humo
- **Fuego y humo con volumen, simulados en la gráfica.** Las llamas suben, se rompen y acaban en punta; el humo se enrosca, sube en coliflor y lo mueve el viento. Rodean lo que tienen delante, alumbran a su alrededor y el humo hace sombra.
- **Componente nuevo, `FireVolume`**, con fuegos hechos: hoguera, antorcha, chimenea, humo de chimenea, humo negro, coche ardiendo, explosión y más. Se maneja también desde los scripts.
- **Los incendios del componente Fire** los usan: arden y humean con ese mismo volumen.
- **Se reflejan** en el suelo mojado y en el agua.
- **Con su calidad**: `fire_quality` (`auto`, `low`, `medium`, `high`...) en los gráficos del proyecto. La automática la baja si la gráfica no llega.

### Bosques
- **Hasta ocho especies de árboles a la vez.** Cada bosque lleva las suyas; antes todos salían con los árboles del que mandaba.
- **Los árboles lejanos cuestan una parte de lo que costaban.** Cada uno se dibuja como una imagen con volumen, hecha con su propia malla, que recibe la luz, la sombra y la niebla como la de verdad. En un valle con cuarenta mil árboles a la vista el frame baja de 41 a 20 ms (RTX 4060 Ti, 1584 × 861).

### De cerca, todo el detalle
- **Los personajes que tienes delante se animan a todos los frames.** El LOD de animación contaba los metros hasta la cámara de la Escena, también en Play y en el juego: un enemigo pegado a ti podía ir a 15 poses por segundo. Ahora decide lo que se notaría en pantalla (medio píxel, `anim.lod.PixelError`) y con la cámara de verdad.
- **Y los lejanos ya no van a saltos**: entre dos poses se ven las intermedias (`anim.lod.Interpolate`).
- **Las texturas de cerca salen nítidas con DLSS y FSR.** El detalle se elegía con la resolución interna y no con la de la pantalla, así que con el escalado llegaban un nivel o dos más borrosas. Ahora cada modelo sube los mips que se ven, según los texeles que caen en cada píxel de la imagen final.
- **Si falta memoria de vídeo, pierde detalle lo lejano.** Antes bajaba todo por igual, también lo que tenías delante. Un modelo recién llegado entra ya con el suyo.
- **Muy de cerca, una textura ya no es una mancha.** Donde se queda corta, el modelo gana nitidez, grano y relieve finos, con la fuerza que tiene su propio dibujo en ese sitio. Se ajusta en general (`texture_detail`) y por material (*De cerca*).
- **El suelo de cerca no se estira.** Las piedras y los surcos se recorren de verdad con la mirada: a ras de suelo, la grava se veía chorreada. Cuesta entre 0,2 y 0,4 ms más en el peor sitio y llega 4 m más lejos.
- **El terreno, las partículas y los contornos** también miran a la cámara del juego y no a la de la Escena.

### Agua con el color de verdad
- **Color natural**: el agua sale del color de lo que lleva. Con taninos, sedimento y algas, y las medidas de laboratorio de cómo absorbe y dispersa la luz cada uno, un río de bosque es ámbar sobre las piedras de la orilla y casi negro en las pozas, sin elegir un color. Hay ocho aguas hechas: torrente, río de bosque, río negro, río ancho, riada, lago alpino, lago glaciar y estanque. Los ríos y lagos nuevos lo traen puesto; los de tus escenas no cambian hasta que marques la casilla.
- **Reflejos de un río, sin puntos sueltos.** El agua refleja la orilla estirada y suave, según lo rizada que esté. Antes algún rayo pasaba entre las hojas y ponía una mota de cielo en mitad del bosque.

### Luz
- **El vidrio refleja la escena de verdad.** Con el trazado de rayos, la luna que tienes delante lanza su propio rayo: un parabrisas refleja el monte que está detrás de la cámara, no un cielo liso. Funciona también con el path tracing.
- **Y la pintura de un coche.** La capa de barniz de un material solo reflejaba el cielo; ahora refleja la carretera, las rocas y los edificios. Sin rayos, usa las sondas de reflexión.
- **Las cosas tocan el suelo.** Con la luz rebotada por rayos faltaba la sombra fina del contacto (unos pies, una caja, la junta de una pared) y todo flotaba un poco. Ahora la lleva (`render.ao.Contact`).
- **El suelo se ve en los reflejos como es**, con su foto y su relieve, y no como una mancha de un solo color.
- **La exposición automática llega siempre al mismo sitio.** Se paraba en cuanto estaba cerca, así que la misma escena quedaba algo más clara u oscura según lo que hubieras mirado antes.
- **El preset Fotorrealista del post-procesado tiene aire limpio.** El polvo que llevaba dejaba la visibilidad en unos cinco kilómetros y lavaba las sombras. En un valle con sol, el contraste de la imagen pasa de 2,8 a 5,1 pasos de luz; una foto parecida tiene 6,2.
- **Nubes de más o de menos** (`extra_clouds`) en el componente Ambiente: se suma a las que trae cada clima. Un día despejado con unos cúmulos sueltos, sin cambiar de clima.

### Suelos y plantas
- **Las piedras y los guijarros pueden ir en su propia capa del terreno** (*Capa de las piedras*, en el componente Hierba): una playa de cantos con piedras de verdad encima de la foto, y del color que digas.
- **Las piedras y las ramas caídas reciben el sol como lo que son.** Se les aplicaba la luz de la hierba y salían casi negras.

### Plantillas nuevas
- **Las 13 plantillas de antes se van; queda *Vacío*.** Los proyectos que hiciste con ellas no cambian.
- **Mundo: valle del río.** Un valle de bosque de 2 × 2 km para recorrerlo a pie, tallado por su río: playas de cantos en las curvas, pozas donde se nada, laderas con cientos de miles de árboles y rocas escaneadas. Con hora, clima, sonido y un vuelo de cámara río abajo.
- **Acción en primera persona.** Un asalto completo a una nave industrial, con patio, nave y sala de control. Fusil y pistola con mira, retroceso, recarga con y sin bala en la recámara, casquillos, fogonazo con su luz, trazadoras y marcas según la superficie.
- **Acción en tercera persona.** Un patio de contenedores al atardecer. Cámara al hombro que no atraviesa paredes, piernas y torso por separado con IK de manos y pies, voltereta y coberturas desde las que asomarse.
- Las dos comparten enemigos que patrullan, buscan cobertura y caen como muñecos, refuerzos, interfaz, objetivos, pausa con ajustes y final con resumen. Cada proyecto lleva sus créditos en `Assets/Creditos.txt`.
- **Se abren ya con DLSS** (o TAA donde no lo hay) y 60 FPS de objetivo.

### Arreglos
- **Un vehículo con las seis congelaciones puestas ya no cierra el juego.** Se queda quieto, como pide.
- **El metal del arma en primera persona ya no sale negro.**
- **Con IK, la mano que agarra un arma ya no se queda atrás al andar.**
- `UIDropdown` tiene su propia **Fuente**, como el texto.

## 3.3.0

**Nubes, niebla, mar y campo como en un render de Blender.** Las nubes son volúmenes con la luz rebotando dentro, a la altura que quieras, y se puede subir hasta ellas. La niebla tiene cuerpo, bancos y rayos de sol. Lo que cruza el agua deja estela, y las olas se arman, rompen y se deshacen en la arena. El suelo no se repite, los arbustos tienen volumen y sombra, y los árboles son nuevos. No cambia ningún formato y las escenas de antes cargan igual; el suelo y los árboles se ven distintos (ver *Cambios a tener en cuenta*).

### El editor
- **Tres modos de ventanas: Blender, Unreal y Unity.** El de Blender es el de siempre, con un editor por área y sin pestañas. Los otros dos tienen paneles con pestañas que se arrastran y se acoplan, con la disposición, los menús, la barra de herramientas, los nombres y los colores de cada uno. Se elige en *Ventana > Modo de la interfaz* o en *Editar > Preferencias > Interfaz*.
- **Al cambiar de modo pregunta antes.** Dice qué hay sin guardar, guarda todo, se cierra y se reabre en la misma escena con la cámara donde estaba. No deja cambiar mientras compila scripts, importa o exporta.
- **Cada modo recuerda sus ventanas** (`CramionEditor.ini`, `CramionEditor_unreal.ini` y `CramionEditor_unity.ini`) y sus disposiciones guardadas. La rejilla, las tablas y los demás ajustes son los mismos en los tres.
- **Si un modo no llega a abrirse, el editor vuelve solo al de Blender** la vez siguiente y lo dice.
- **Al volver al editor, la imagen está como la dejaste.** En segundo plano va a 10 FPS, la gráfica baja de reloj y la calidad automática lo tomaba por una gráfica floja: lo bajaba todo y al volver se veía unos segundos en baja.
- **Opciones nuevas al abrir el editor**: `--ui-mode blender|unreal|unity`, `--scene <uuid>`, `--camera x,y,z,yaw,pitch` y `--wait-pid <pid>`. Por MCP, `editor_state` trae `ui_mode`.

### Nubes
- **Nubes nuevas, como las de Cycles.** Cúmulos con forma de coliflor, base plana y oscura, cima blanca y borde encendido a contraluz. Cada nube se da sombra a sí misma y a las de al lado, y el relieve se lee también en la cara que no toca el sol. La luz pasa por dentro de la nube con muchos rebotes, así que la panza sale azul grisácea, como en un render, y no de un gris plano.
- **Con poca cobertura, cúmulos sueltos de buen tiempo.** Más anchos que altos, con la base plana y casi a la misma altura, la orilla rota en jirones que dejan ver el cielo, y alguno grande con muchos pequeños alrededor.
- **A la altura que quieras.** En el componente Cielo, *Altura de la base (m)* va de 0 a 12 000 m y *Grosor (m)* de 100 a 12 000 m. *Altura de la cima (m)* dice hasta dónde llegan las torres y también se puede cambiar.
- **Se puede subir a ellas.** La cámara entra en la capa, la atraviesa y la ve desde arriba. Una montaña se mete en las nubes y la cumbre asoma por encima; el suelo y el mar se ven entre los claros. Antes las nubes eran un fondo: quedaban siempre detrás de todo.
- **Cada nube tiene la base a una altura algo distinta** y las del fondo se funden con la bruma, sin una línea donde se acaban.
- **También delante del agua, el vidrio y las partículas**, y con el trazado completo. La sombra de las nubes cae ahora sobre el mar.
- **El agua y los espejos reflejan el cielo con sus nubes**, también el que no se ve en pantalla. Antes ahí salía el cielo despejado y en el agua cercana quedaban manchas de otro color.
- **Las nubes también alumbran.** La luz que llega del cielo es la del cielo con sus nubes, no la de un cielo despejado: en un día nublado las sombras dejan de ser azul tinta y se aclaran (a la sombra de una piedra llega alrededor de un 50 % más de luz con cobertura 0,4). Pasa igual en los reflejos, en la espuma y con el trazado completo.
- **El atardecer las pinta**: la base se queda dorada o rojiza y la cima, más clara, como cuando el sol ya solo alcanza lo alto.
- **La sombra en el suelo tiene en cuenta la altura**: una cumbre que asoma por encima de las nubes está al sol y el valle de debajo, a la sombra.
- **Las cimas ya no van y vienen con cada racha de viento.**
- **Las escenas de antes cargan igual.** Con el mismo número de cobertura tapan más o menos la misma parte de cielo: por debajo de 0,25 sale alguna nube más, y entre 0,35 y 0,5 queda algún claro más.

### Niebla
- **Niebla con volumen, como la de Blender Cycles.** Tiene cuerpo y la luz entra en ella: rayos entre los árboles, la sombra de una roca en el aire, un halo suave en cada farola y el haz que entra por una ventana. Antes la niebla era un color liso puesto encima de la imagen.
- **Es irregular y se mueve.** Se rompe en bancos y jirones que arrastra el viento, se espesa en las hondonadas y las copas de los árboles salen por encima. Eliges cuánto se rompe (*Niebla: bancos*), lo que mide cada banco y el viento.
- **El color de cada hora.** Cálida cerca del sol, azulada de espaldas a él, dorada al atardecer y azul con la luna.
- **A la altura de tu mapa.** *Niebla: altura de la base (m)* dice dónde está el fondo del valle o el agua. Antes se contaba siempre desde la altura 0.
- **También delante del agua, el vidrio y las partículas.**
- **El volumen de niebla** (`FogVolume`) lleva la misma luz, se hace sombra a sí mismo y puede quedarse pegado al suelo con *Cae con la altura*.
- **Una escena nueva ya trae niebla baja en bancos.** Las plantillas 2D y de mundo abierto siguen con el aire de antes.
- **Al abrir una escena guardada se ve igual de lejos que antes**, porque su densidad y su caída no cambian. Lo que cambia es que esa niebla ahora tiene luz, sombras y bancos suaves. Con *Niebla: bancos* a 0 vuelve a ser lisa.

### Agua
- **Todo lo que cruza el agua deja estela, como un barco.** Detrás queda la espuma, que hace remolinos, se ensancha y se deshace a manchas; a los lados se abren las olas en V, con su cresta de espuma si van empinadas. El agua revuelta se queda lisa un buen rato. En *Agua > Física*: *Estela* (cuánta espuma) y *Duración de la estela* (20 s de fábrica).
- **Llega lejos.** La estela de una barca se ve a 150 m de la cámara. Antes la espuma se cortaba a cinco metros y duraba dos segundos.
- **También sin collider.** Un barco hecho de muchas piezas que mueve un script o una animación cuenta como un solo casco y hace sus olas. Y lo que está quieto en un río, por el que pasa la corriente, vuelve a dejar la suya.
- **Una barca abre olas de su tamaño** (unos 15 cm a 4,5 m/s). Una persona mueve lo mismo que antes.
- **El mar de lejos ya no es un espejo.** Refleja lo que refleja un mar con olas, así que se ve azul hasta el horizonte y no del color del cielo, y el sol deja un camino ancho de brillos.
- **Rachas de viento**: manchas más rizadas y más lisas que corren por la superficie. De cerca, el agua lleva un rizado más fino.
- **Espuma nueva.** El dibujo sale de arrastrar burbujas con un agua revuelta: hilos que se rompen y huecos de todos los tamaños. Se sigue viendo el encaje a 40 m.
- **Cáusticas nuevas**, hechas desviando la luz rayo a rayo. Juntan la luz en las rayas y la quitan de los huecos, así que el fondo ya no sale más claro dentro del agua que fuera.

### Playas y olas
- **Las olas de la orilla se arman, rompen y suben por la arena.** Vienen anchas de mar adentro, se frenan y se juntan al perder fondo, se afilan y rompen: se derraman en una playa tendida, vuelcan con su labio en una más empinada y suben sin romper en una muy empinada. Antes era un bulto que avanzaba.
- **Vienen en series**, cada ola de su tamaño, con ratos más tranquilos. La cresta sube y baja a lo largo, se curva con la costa y rompe antes por un lado que por otro.
- **La espuma nace donde rompe la ola.** Sale densa, se abre en encaje, se estira con el agua que vuelve y se deshace. Ninguna ola repite el dibujo de otra.
- **El agua y la arena se funden.** El borde lo decide el agua que hay en cada píxel, no el cruce de dos mallas: ya no se ven dos láminas una encima de otra ni triángulos oscuros en la arena casi llana.
- **La arena se queda mojada**, más oscura y brillante, y se seca en medio minuto con el borde suave.
- **El color del mar sale del fondo**: arena, verdoso y turquesa, según lo que la luz anda dentro del agua. Donde rompe, va turbia de arena. Un río que llega al mar es una sola agua con él.
- **Se flota en la misma ola que se ve**: `Water::height`, las sondas y el nado usan la misma cuenta.
- **Tres ajustes** en el agua de tipo océano y lago: *Olas en la playa* (`shore_waves`: 0 apagadas y sin coste, 1 una playa normal, 3 temporal), *Variedad* (`shore_variety`) y *Fuerza de la rotura* (`shore_break`).

### Arbustos, maleza y sombra de las plantas
- **Las plantas y la hierba alta dan sombra del sol**: en el suelo, en las rocas y en los personajes, y también entre ellas. Los arbustos ya no dejan pasar la luz. Se quita con `grass_shadows` (Graphics).
- **21 especies nuevas hechas por el motor**, sin modelos de fuera. Arbustos: boj y lentisco, jara, retama, aulaga, espino, romero, brezo alto, sauce de ribera y brote de árbol. Zarza e hiedra. Helecho grande, caña y macolla alta. Y lo caído en el suelo: ramas secas, ramitas, hojarasca, piñas, setas, piedras y guijarros. Con las de antes son 37.
- **Los arbustos son geometría**, no recortes planos: de cerca, tronco, ramas, ramitas y hojas. De lejos, una mata con la misma silueta, el mismo color y la misma luz. Cada especie tiene tres formas, y cada mata su tamaño, su giro y su tono.
- **Las matas ya no salen negras** y el césped ya no se pone blanco a contraluz.
- **El matorral crece en corros**: manchas de 10 a 40 metros con claros limpios entre medias, más largas en el borde del bosque. Se regula con *Arbustos en corros* (`species_groves`: 1 en manchas, 0 repartidos por igual).
- **Los arbustos toman el tono del prado**: verde oliva en una hierba dorada, verdes en una fresca.
- **Una casilla para cada especie** en el componente Hierba, con *Mezcla* en **Por especies**: se enciende o se apaga, y lleva su cantidad y su tamaño. Un clic prepara un paisaje entero: Pradera, Bosque, Matorral mediterráneo, Ribera, Montaña, Seco, Todas o Ninguna.
- **Generar terreno** tiene una sección *Maleza y plantas* con las mismas casillas, y el botón *Aplicar solo las plantas*, que las cambia sin rehacer el terreno.
- **Desde un script de C++ y por MCP**: `setField("Grass", "species_boj", true)`, `species_boj_amount`, `species_boj_size` y `species_preset`. Herramienta nueva `terrain_plants`; `generate_terrain` acepta `plants` y `species`.
- **Coste** en una RTX 4060 Ti, a 1600×900 con trazado completo y DLSS: la sombra, unos 0,27 ms; los arbustos y la maleza, entre 0,2 y 0,7 ms en un campo normal y hasta 1,1 ms metido en el matorral más cerrado. La memoria la ocupan solo las especies encendidas, menos de 50 MB con todas.

### Suelo de los terrenos
- **El suelo ya no se repite.** Las texturas no se pegan en baldosas: cada trozo enseña una parte distinta de la foto, girada y corrida, y las piedras quedan enteras en las juntas. De lejos la foto se usa más grande, así que un monte tiene piedra que mirar y no una cuadrícula. Las paredes se pintan de lado, sin estirarse, y las de roca llevan estratos. Las capas se mezclan por su altura, con el borde roto, y hay manchas de tono de 7 a 300 m.
- **Suelos de foto.** *Generar terreno* tiene un apartado **Suelo** con seis juegos de ocho capas: Templado, Mediterráneo seco, Montaña y nieve, Volcánico, Desierto y Costa. Cada capa alterna dos fotos por zonas y se cambia por cualquiera de las 28 de la biblioteca (dominio público). En un terreno que ya existe, el botón *Biblioteca…* de cada capa hace lo mismo.
- **Relieve de cerca.** Hasta 12 m de la cámara, las piedras y los surcos tienen volumen y se dan sombra.
- **Un llano mirando al sol ya no sale casi blanco**: la tierra, la arena y la roca se iluminan como superficies ásperas.
- **Ajustes** en `Terrain` y `TerrainGrid`: *Sin repetición* (`no_repeat`), *Manchas del suelo* (`variation`) y *Relieve de cerca* (`close_relief`). Consola: `render.terrain.GroundQuality`.

### Árboles
- **Árboles nuevos.** Todas las especies se han rehecho con hojas y cortezas escaneadas de árboles de verdad, con el porte de cada una: ramas que se ven dentro de la copa, huecos por los que pasa el cielo, bordes irregulares, raíces que entran en el suelo, musgo por la cara norte y ramas secas.
- **Doce especies**: pino, abeto, roble, abedul, palmera, sauce y, nuevas, encina, olivo, chopo, ciprés, pino piñonero y árbol seco.
- **Ninguno repetido.** Cada especie tiene seis árboles distintos, uno de ellos viejo y medio seco, y cada uno sale con su tono de verde. *Sequedad* (`dryness`) amarillea un bosque entero, del verde fresco al pajizo del final del verano.
- **De lejos, con luz.** Las copas lejanas son masas con sol y sombra, y el paso de un nivel de detalle a otro se funde.
- **Interruptores.** Cada especie se puede apagar sin que las demás se muevan de sitio. Con *Aspecto* en **Clásico** los árboles son exactamente los de antes.
- **Cuestan menos que los de antes**: en un bosque cerrado, a 1600×900 en una RTX 4060 Ti, alrededor de 1 ms menos por fotograma.
- **Generar terreno** los planta con mezclas preparadas (monte mediterráneo, ribera, costa cálida…).

### Cielo, agua y física
- **El cielo cambia al subir.** Se calcula desde la altura de la cámara: junto a las nubes queda la mitad de aire encima, así que el azul es más oscuro y el horizonte, más limpio. A ras de suelo sale igual que antes.
- **Las nubes, la niebla y el mar se funden en el horizonte.** Cada uno lleva el aire que hay hasta él. Desde muy alto ya no sale una raya donde se acaba el mar.
- **El agua moja lo que toca.** La roca, el muro y la arena quedan más oscuros y brillantes hasta donde llega la ola, con el borde irregular; por debajo de la superficie, oscuros y mates.
- **Un cuerpo dormido que se mueve desde un script vuelve a avisar de sus choques.** Al dormirse, su contacto se guardaba y nadie lo quitaba al recolocarlo: no daba `CollisionExit`, y su siguiente golpe contra el mismo objeto tampoco daba `CollisionEnter`. Prueba nueva en `CramionPhysicsTests`.
- **Las formas (blend shapes) se mueven también en los modelos con material propio.** Con un `.crmat` puesto, `setBlendShape` no hacía nada.
- **Las montañas lejanas ya no se manchan de negro con el trazado completo.** De lejos la cámara dibuja el terreno simplificado y los rayos lo tienen entero: arrancaban metros por dentro de la ladera y chocaban con ella. Ahora arrancan de donde de verdad está.
- **Un personaje con muchas formas ya no gasta de más en las sombras.** Su esfera crecía con la suma de todas a la vez, decenas de metros en un modelo con cincuenta, y se dibujaba en todas las cascadas. Ahora solo cuentan las que tienen peso.
- **Al importar un glTF, los vértices iguales de huesos distintos ya no se cosen.** Se unían mirando el sitio, la normal y las UV, y se quedaban con los pesos del primero: lo que se toca y luego se separa salía con triángulos estirados. Vuelve a importar el modelo si te pasaba.
- **El agua ya no cierra el juego en los móviles sin *dynamic rendering*.**

### Memoria de vídeo y materiales
- **Las texturas ya no se quedan borrosas cuando se llena la memoria de vídeo.** Con el trazado de rayos encendido, cada cambio de detalle dejaba viva la versión vieja de la textura, y los huecos del asignador contaban como ocupados. El motor creía que no quedaba sitio, bajaba el detalle de todo y ya no lo subía. Ahora la escena de rayos y la cámara comparten una sola copia de cada imagen, la que deja de usarse se suelta al momento, y el detalle vuelve a subir solo. En un mundo grande con todo encendido se liberan varios cientos de MB.
- **El reparto se asienta en segundos.** Antes de pedir menos detalle a todos espera a que bajen los que ya lo han pedido, y bajar tiene sus propios hilos: no hace cola detrás de lo que sube. Cuando algo no cabe, tarda cada vez más en volver a pedirlo, hasta que la cámara se mueve.
- **Las hojas lejanas ya no salen blancas a contraluz** con el trazado completo. De lejos una hoja mide menos que un píxel, y su brillo se repartía como si fuera un espejo.
- **Cruzar un mapa grande con el trazado de rayos ya no para el juego.** Cada vez que entraba o salía una tesela de terreno, o que una malla hecha por código dejaba su sitio a otra, se rehacía la escena de rayos entera: en un mapa con 1 400 modelos, de 2 a 5 segundos parado. Ahora entra solo lo que cambia, una pieza por fotograma. En ese mapa el peor fotograma del cruce pasa de 4 000 a 30 ms.
- **Los personajes entran en los rayos solo cuando se mueven.** Con el trazado de rayos, cada personaje rehacía sus triángulos en todos los fotogramas, también quieto. Ahora se rehacen los que han cambiado, y los lejanos por turnos.
- **Con la memoria de vídeo llena, el juego ya no se arrastra.** Lo que la gráfica usa en cada fotograma es lo último en irse, las mallas y texturas grandes devuelven su memoria en cuanto se sueltan, y si aun así no cabe, las sombras del sol bajan solas a 4096 (a 6144 ocupan 720 MB) y ese sitio va a las texturas. El registro lo avisa; se olvida al cambiar de escena o de ajustes.
- **Lo que leen los rayos ya no se va de la tarjeta gráfica.** Con la memoria de vídeo llena, Windows podía sacar justo la escena de rayos, y la luz rebotada pasaba de 1,5 a más de 40 ms. Ahora va en su propio almacén con prioridad, y las texturas grandes devuelven su memoria en cuanto se sueltan.
- **Una escena con terreno y sin ningún modelo también tiene rayos.**
- **La calidad automática cuida la imagen.** Con DLSS, FSR 3 o el TAA del motor, cuando faltan FPS baja antes la resolución interna que los modelos, los reflejos o la luz rebotada. En una GPU de gama alta el detalle de los modelos ya no baja tanto que a cuatro metros una cara se quede sin rasgos.
- **El perfilador separa lo que cuesta la escena de rayos** en subidas y terreno, personajes y lista de objetos.
- **`s.translucency` en los sombreadores de superficie**: cuánta luz deja pasar una lámina fina (hojas, espigas, telas). La cara que da la espalda al sol se ilumina con lo que entra por la otra, como en el follaje del motor. Antes un sombreador propio salía siempre opaco, dijera lo que dijera el material.

### Cambios a tener en cuenta
- **Los terrenos que ya existían cambian de aspecto aunque no se toque nada**: *Sin repetición* viene encendida para todos. Son las mismas texturas, colocadas y mezcladas de otra manera; no cambian la forma, los choques ni los archivos. Para dejarlo como estaba, se apaga en el `Terrain` o en el `TerrainGrid`. Un dibujo que tenga que ir en baldosas (adoquines, losas, ladrillo, tablas) sigue igual si la capa o su imagen se llaman así; si no, *Sin repetición (esta capa)* a 0.
- **Los árboles también**: pasan al aspecto Realista. Con *Aspecto* en Clásico vuelven los de antes.
- **La maleza nueva está apagada en las escenas guardadas**: se ven con sus mismas plantas, ahora con sombra.
- **Las playas con olas** (`shore_waves` por encima de 0) rompen de otra manera y mojan más arena.

## 3.2.1

**El agua se adapta a lo que toca, y el trazado completo queda limpio en mundos grandes.** Arreglos de la 3.2.0; no cambia ningún formato ni hay que tocar nada en los proyectos.

- **Ya no hay paredes que parpadean en negro lejos del centro del mapa.** Con el trazado completo, a más de un kilómetro y medio del origen del mundo los rayos salían de dentro de las paredes: la posición de cada píxel se sacaba con la inversa de la cámara entera, y a esas distancias se iba hasta 60 cm de su sitio, cada fotograma hacia un lado. Ahora se mide desde la cámara (`depth_position.glsl`) y lo que mide el mundo no entra en la cuenta. Lo usan también las sombras, la luz rebotada y los reflejos por rayos, la luz horneada, el agua y las nubes.
- **La luz atraviesa la hierba y las hojas en el path tracing**, igual que con los rayos normales: el sol por detrás las enciende, en vez de dejarlas grises y apagadas. Ray Reconstruction recibe el color de lo que las atraviesa, así que tampoco las limpia hasta dejarlas pardas.
- **Un prado a contraluz ya no queda blanco.** El brillo rasante de la brizna subía hasta espejo; ahora, hasta lo que deja su rugosidad, y manda el verde de la luz que la atraviesa. Con el sol a favor no cambia.
- **Las nubes y las estrellas no se emborronan lejos del centro.** Al reproyectar el cielo de un fotograma al siguiente se perdían 2 píxeles de media a 3 km. `core::inverse` calcula ahora en doble precisión, y `core::reprojection` une dos cámaras sin pasar por números enormes.
- **El editor se cierra al momento aunque una IA le esté preguntando algo.** Una petición del MCP que llegaba justo al cerrar dejaba el proceso vivo y sin ventana hasta 2 minutos, esperando una respuesta que ya nadie iba a dar. Ahora recibe un 503. Prueba nueva: `CramionMcpServerTests`.

### Agua
- **La ola llega hasta la piedra.** Alrededor de una roca, un poste o un muro el agua se quedaba quieta mientras la ola pasaba: el mapa del fondo contaba la roca como si fuera la orilla. Ahora el fondo es solo el terreno, y la ola choca contra el objeto, sube por la cara que le da, lo rodea y deja espuma donde golpea. `water_ripples.comp` lo calcula con la misma ola que se ve; la CPU (`water::RippleField`), igual.
- **Mover algo por el agua es fluido a cualquier velocidad de imagen.** Las ondas avanzaban a golpes de 1/60 s: a 144 FPS, más de la mitad de los fotogramas no las movían, y a 45 unos avanzaban uno y otros dos. Ahora cada fotograma avanza lo que ha durado.
- **Una barca levanta su ola de proa** y deja espuma a lo largo del casco y en la estela, según lo rápido que va. También una caja o cualquier cosa ancha que se mueva por el agua.
- **Lo que está medio sumergido no se parte en trozos.** La refracción acorta su desvío hasta lo que de verdad hay detrás del agua: un poste o una pierna ya no salen repetidos alrededor de sí mismos.
- **La sombra bajo el agua es suave**, repartida por lo hondo, y no una mancha azul de tinta en la superficie.
- **Bajo el agua**: el dibujo de la luz en el fondo es más fino y se pierde con la distancia, y con la cámara a medias la línea del agua queda lisa.
- **Las olas de la orilla no dan un escalón** al pasar de una a la siguiente.

### Editor y mundo
- **La cámara llega a las nubes.** Al pasar de 2 km de altura, el mundo se volvía a centrar y la cámara regresaba abajo. Ahora se sube hasta 16 km.
- **Una luz pequeña hace sombra de lo que tiene cerca.** Con menos de 2 m de alcance, lo que estaba a menos de 20 cm no tapaba: la brasa de un farol o la de un pecho atravesaba la pared. Vale para los mapas y para los rayos.
- **El editor sigue trabajando tapado por otra ventana** si una IA lo está usando o está cargando. Minimizado sigue sin dibujar.

## 3.2.0

**Luz de cine, agua y praderas de verdad.** El sol hace sombra en todo el paisaje, hasta 8 km, y también con lo que no sale en la imagen; las cascadas se ajustan desde la luz. El **path tracing** ya sirve para jugar en las GPU RTX, con DLSS Ray Reconstruction. El **agua** es nueva: ondas de centímetros que chocan y rebotan, olas que se achican con el fondo y rompen en la orilla, espuma de encaje y la cámara a medias sin huecos. La **hierba** es una pradera, con matas de muchos tamaños y 16 plantas. Además, cortezas y abetos nuevos, una sección de **Luz física** con el preset **Fotorrealista** (apagada por defecto) y niveles de detalle hechos a mano. Las escenas, prefabs, `.crdata` y juegos de antes cargan igual; lo que cambia de aspecto está en *Cambios a tener en cuenta*.

### Sombras del sol: cascadas y sombras lejanas
- **Sombras lejanas** (`far_shadows`, activas por defecto). Más allá de las cascadas (100 m) todo quedaba a pleno sol: árboles sin sombra, laderas planas, un monte que no tapaba nada. Ahora una capa más del mapa de sombras cubre el resto del paisaje, hasta 8 km:
  - hasta tres niveles alrededor de la cámara, cada uno unas cuatro veces más grande, con lo que no se mueve: terreno, árboles, casas y bloques;
  - un cuarto más para lo animado (un personaje de veinte metros a 300 m), cada frame y solo si lo hay.
  - Los niveles se redibujan por turnos, nunca dos en el mismo frame, cuando la cámara se aleja, gira el sol o cambia algo dentro. Girar la cámara no redibuja ninguno.
  - Las leen la iluminación, el aire, el agua, el vidrio y las partículas. Con trazado de rayos manda la más oscura de las dos.
- **Lo que no sale en la imagen también da sombra.** Un árbol a tu espalda, un monte a un lado o una torre fuera de plano siguen haciendo sombra sobre lo que ves. Antes, el terreno solo proyectaba con los trozos elegidos para la cámara, los árboles solo hasta su distancia de sombras y lo alto que quedaba a más de unos 76 m hacia el sol se descartaba. Ahora cada mapa elige lo suyo con el volumen que va de él al sol, y los árboles se reparten en la GPU (`foliage_shadow_cull.comp`).
- **Cascadas a tu medida** (componente Luz, direccional, grupo **Cascadas (CSM)**): distancia de sombras (`csm_distance`), reparto (`csm_distribution`), dónde acaba cada cascada a mano (`csm_split_1` a `csm_split_3`), mezcla entre ellas (`csm_blend`), sombras lejanas (`far_shadows`) y hasta dónde (`far_shadow_distance`, 0 = automático).
- **La distancia de sombras del jugador** (`shadow_distance`) llega ahora a 1000 m. La ventana Configuración gráfica enseña los **mapas en uso**: qué cubre cada uno y cuánto mide su texel. El MCP `graphics_settings` devuelve y cambia lo mismo.
- **La sombra de un bosque es la de sus hojas y cuesta menos de la mitad.** Cada especie se dibuja una vez desde el sol, con su malla de más detalle y en 16 rumbos, y en los mapas cada árbol pone su silueta con relieve (`vk/FoliageSilhouettes.h`): se ven los pisos del pino y los claros del abedul. En un pinar cerrado, con todos los árboles haciendo sombra, las cascadas bajan de 12,1 a 4,7 ms; el motor 3.1.3, que solo contaba los de alrededor, gasta 5,2. Los que están a menos de 18 m siguen con su malla. Ocupa 28 MB, solo si hay árboles.
- **Un terreno con agujeros cuesta menos**: solo los trozos que los tocan descartan píxeles, en la imagen y en las sombras.
- **Bajo tierra** (una mina, una cueva), los mapas del sol se quedan con los árboles de alrededor: los del monte de encima no añadían nada.
- **La hierba en sombra ya no se queda negra**: la oclusión de pantalla la oscurecía dos veces.

  Coste medido con una RTX 4060 Ti (1680×1050): en un valle con 1600 bosques, todas las sombras del sol cuestan 0,7 ms por frame. Redibujar un mapa lejano, 0,6 ms como mucho. Con las cascadas a 200 m cuesta lo mismo que a 100 m.

### Path tracing en tiempo real
- **Trazado completo para jugar** (`path_tracing_realtime`, apagado por defecto). La luz de cada píxel sale de un camino por frame: sol, cielo, luces, rebotes y reflejos, como en Cycles o Arnold. DLSS Ray Reconstruction le quita el ruido en vez de DLSS. Hace falta una GPU RTX con el driver 580 o más nuevo; en las demás, la opción avisa y el juego sigue con el render de siempre.
  - Está en Configuración gráfica, en el botón **Path Tracing** de la vista Escena, en `Graphics::set` y en el MCP.
  - `path_tracing_realtime_bounces` (1 a 8), `path_tracing_realtime_samples` (caminos por píxel, 1 a 4) y `path_tracing_sun_angle` (diámetro del sol en grados: más grande, sombras más suaves).
  - De lectura: `path_tracing_realtime_supported` y `path_tracing_realtime_status`, que dice por qué no está.
  - Con el presupuesto adaptativo elige el modo de DLSS que llega a los FPS pedidos. En una RTX 4060 Ti, a 1680×1050 y sin escalar: 17,0 ms en un valle con 1600 bosques y 13,5 ms en una arena con un personaje de veinte metros. Con 60 FPS de objetivo, el valle baja a 9,5 ms.
- **El path tracing de referencia y los rayos ganan calidad**: el metal rugoso conserva su energía (GGX de dispersión múltiple) y los brillos de segundo rebote no llenan la imagen de puntos (*Filter Glossy*, como en Cycles).

### Árboles
- **Cortezas nuevas de roble, pino, abeto y abedul.** Crestas y surcos de borde roto, escamas por capas, grietas finas, liquen y papel que se levanta. El contraste lo hace el relieve y no el color, y el tono cambia por zonas para que no se note la repetición, que además es más grande.
- **El abeto tiene agujas de verdad**: finas (1,5 mm) y en brotes, en vez de un peine ancho. La copa acaba en punta.
- **Los árboles lejanos se parecen al de cerca.** Sus hojas eran dos o tres veces más grandes de la cuenta y la copa ocupaba hasta un 50 % más. Ahora ocupa entre un 99 y un 122 % de la de cerca y las hojas miden lo mismo.
- **Ya no se ve a través de las copas lejanas**: cada tarjeta recorta con su propio ruido.
- **La luz de las copas sigue al path tracing.** El sol se reparte dentro de la copa y se apaga con los metros de hojas que hay hasta él, la luz rebotada atraviesa la hoja y el lado en sombra de un abeto ya no sale negro. Medido contra el trazado del propio motor, en sombra: 35, 36, 24 frente a 37, 37, 24.
- **Las agujas no brillan como plástico** con el sol de lado.
- **Con rayos ya no hay picos negros al pie de los troncos**: la madera que ven los rayos cabe siempre dentro de la que se dibuja (`asset::buildTreeRays`).

### Niveles de detalle hechos a mano
- **Un modelo con piezas `_LOD1`, `_LOD2`… las usa** en vez de las que simplifica el motor. Valen hasta siete niveles y la consola dice cuáles ha cogido (`[Modelo] …: 7 LODs a mano`).

### Desenfoque de la cámara
- **La profundidad de campo cuesta entre cuatro y once veces menos**, con la misma lente y el mismo desenfoque. Un mapa diminuto (`dof_tiles.frag`) guarda lo más cercano de cada zona, y cada píxel recoge solo hasta donde puede llegarle algo desenfocado; donde todo está enfocado no lee nada. En una RTX 4060 Ti, a 1680×1050: de 3,1 a 0,4 ms en un valle, de 3,9 a 0,35 en una arena y de 2,7 a 0,85 entre la hierba.
- **Ya no deja una malla de puntos en lo desenfocado**: las muestras van mucho más juntas.
- **El desenfoque de movimiento** lee una muestra por píxel de rastro en vez de 24 siempre: igual de suave.

### Memoria de vídeo
- **Con la tarjeta llena, lo que más se usa se queda en ella** (`VK_EXT_memory_priority`): la imagen y los mapas de sombras van antes que las texturas. Al llenarse, el driver mandaba a la RAM justo lo último creado, que suelen ser los mapas de sombras o los del trazado. Con una tarjeta de 8 GB y el editor y el juego abiertos a la vez, lo peor al encender el path tracing pasa de 82 a 38 ms por frame mientras se asienta.
- **Cambiar de DLSS a Ray Reconstruction y volver ya no deja memoria ocupada.**
- **Al apagar los rayos con la tarjeta llena, su memoria se libera en un segundo.** Antes, en diez.

### Vulkan
- **Sin errores propios en la capa de validación**, tampoco en la de sincronización. Se corrigen dos que ya venían: los datos de los micromapas de opacidad van alineados a 256 bytes y las copias de historia de la GI, los reflejos y las sombras por rayos esperan a la del frame anterior.

### Agua
- **Entrar en el agua la mueve como en la vida real.** Al andar salen ondas de 2,5 cm, al correr de 5 y al caer desde 2 m de 9. Se abren, se frenan y se apagan. Antes eran de 40 a 50 cm y el agua saltaba. Ahora cada cuerpo aparta el agua que ocupa y la GPU mueve las ondas (`water_ripples.comp`, dos rejillas de 5 y 20 cm). Se ven por el brillo y por un poco de espuma, no por la altura.
- **Las ondas chocan y rebotan** en rocas, postes, muros y cascos, y no suben por la orilla. El motor mira desde arriba lo que se dibuja (`WaterField`, `water_maps.comp`), no solo los colliders.
- **Las olas ya no atraviesan el suelo.** Se achican con la profundidad de verdad: terreno, bloques y objetos. En la playa se levantan, rompen y mueren en la arena, con una línea de agua que sube y baja. Entre ola y ola queda agua clara.
- **Dentro de una barca no hay agua**, flote o esté amarrada. Cada píxel del agua sabe por dónde va el casco, así que la ola llega hasta la madera y no la pasa. Una rampa, un escalón o una balsa se siguen mojando.
- **Lo que flota se mece y no bota.** Una caja que cae desde 3 m queda quieta en unos 3 segundos. Lo ligero flota más alto que lo pesado, según la masa y el volumen. Nada de lo que flotaba se hunde.
- **Espuma de verdad.** Nace donde la ola rompe, en la orilla y en los objetos, con forma de encaje y burbujas. Se deshace en pocos segundos y se la lleva el agua. En rocas, postes y cascos es una orla de medio metro como mucho, y a la sombra es gris clara y no azul. Un lago en calma ya no tiene una banda blanca en la orilla.
- **Ríos.** El agua blanca sale solo donde algo la hace: escalones, cuestas fuertes, sitios estrechos, la orilla de fuera de las curvas y detrás de las piedras. El resto baja liso.
- **La cámara a medias no deja ver el vacío.** Cada píxel sabe si está por encima o por debajo de la ola. Las dos mitades se tocan en un menisco fino (`water_line.frag`), con olas o sin ellas, también en los mundos de bloques.
- **El agua refleja lo lejano.** Los árboles y los montes que se ven en pantalla a más de 70 m salen en el reflejo, rotos por las olas. Antes quedaba su silueta rellena de cielo pálido.
- **Un lago dentro de una mina o una cueva** ya no toma por fondo el terreno que tiene encima.
- **Desde debajo se ve la superficie**, con el círculo de cielo y el reflejo del fondo, en vez de un color plano. Los rayos de sol y las motas llegan hasta ella, sin una raya recta en el horizonte (`waterInside` en `water_common.glsl`).
- **Un mar lejano ya no apaga las ondas** de un río o de un lago más alto. Con dos vistas abiertas en el editor, la segunda no toca las ondas de la primera.
- **Propiedades nuevas** del componente Agua, grupo *Física*: *Ondas al moverse* (`ripple_strength`, 1), *Espuma en los objetos* (`contact_foam`, 1) y *Barcas sin agua dentro* (`dry_hulls`, sí).

  Coste medido con una RTX 4060 Ti (1680×1050, calidad alta, editor abierto), en milisegundos, antes y ahora: mar abierto 1,39 → 1,72; playa 1,75 → 2,12; lago 2,82 → 1,19; piscina 3,73 → 1,44; con la cámara dentro de la piscina 3,30 → 1,72 y dentro del mar 1,45 → 2,15; río 2,64 → 0,87; rocas y muelle de cerca 3,28 → 1,77. En calidad baja, la playa 0,90 → 1,09. Los reflejos se siguen ahora por tandas y lo que tapa la tierra no se calcula.

### Hierba y plantas
- **Dieciséis plantas hechas por el motor** crecen entre la hierba, sin modelos de fuera: hierba corta, hierba alta con espiga, mata seca, trébol, llantén, helecho, junco, totora, margarita, amapola, botón de oro, espliego, cardo, ortiga, brezo y arbustillo. Cada una tiene tres formas y tres niveles de detalle, se mece con el viento y se aparta cuando algo la pisa.
- **Cada planta crece donde le toca**: en corros y según la capa del terreno, la pendiente, la altura y la humedad, que sube en lo hondo, en las orillas y a la sombra de los árboles. Helechos bajo los árboles, juncos y totoras en la orilla, flores y cardos al sol.
- **Grupo Plantas en el componente Hierba** (`Grass`): una mezcla hecha (`plants_mix`: Automática, Solo hierba, Prado, Monte seco, Bosque húmedo, Ribera o Páramo) o una lista a medida de hasta 16, cada una con su peso, tamaño, tinte, corros, capa, humedad, pendiente y alturas.
- **Briznas nuevas**: con curva, nervio, puntas secas o rotas y anchos distintos. Forman matas de muchos tamaños, sueltas y en grupos, con claros entre ellas. La luz atraviesa la hoja, unas matas dan sombra a otras y el pie queda oscuro sin llegar a negro.
- **El prado ya no se acaba a unos metros.** Más allá de las briznas sigue en matas anchas (`far_distance`, 150 m) y, después, el suelo pinta el mismo prado: mismas manchas, mismo tono, misma luz. No se ve ninguna línea. Mirado desde arriba también se dibuja brizna a brizna, sin geometría.
- **Los bordes son naturales**: la hierba entra en el camino a lenguas, con brotes sueltos, y ya no hay una franja lisa entre la hierba y la tierra.
- **En PC modestos (perfil Bajo) se ve la misma pradera** con menos detalle. Antes eran palitos sueltos sobre un suelo liso.
- **En el modo compatible** (GPU viejas y móviles) la hierba ya no sale casi negra.
- **Gasta menos memoria**: 20 bytes por brizna en vez de 32 y listas a la medida de lo que cabe en la vista. En TitanOfFury, 85 MB menos de vídeo.

### Luz física (post-procesado)
- **Sol físico** (`physical_sun`). Color e intensidad del sol según la luz que deja pasar la atmósfera (Rayleigh, Mie y ozono, los coeficientes de `sky_lut.frag`, integrados en 64 pasos una vez por frame, `CramionFX/scene/Atmosphere.h`). Con el sol a 90° da (1, 0,965, 0,91) e intensidad 2,83; a 10°, (1, 0,82, 0,60) y 2,16; a 2°, (1, 0,55, 0,17) y 1,04. En el horizonte llega a 0 sin salto. El color y la intensidad de la Luz direccional no cuentan; su dirección, sus sombras y sus capas sí. El disco del sol se tiñe igual (`VulkanRenderer::setSunDiskTint`). De noche, la luna de siempre.
- **Cielo físico** (`physical_sky`). La atmósfera tal cual en lugar de la foto HDR o del degradado del Sky. La foto sigue cargada, así que volver atrás es inmediato. Cielo, sol, irradiancia, reflejos y niebla salen del mismo aire.
- **Perspectiva aérea** (`aerial_perspective`, 0 = apagada). Extinción por color de Rayleigh y Mie con la altura (escalas de 8 km y 1,2 km), hacia el horizonte del cielo en la dirección de la mirada. 1 = se ve a unos 80 km, 2 = unos 40 km, 4 = unos 20 km. La aplican lo opaco, el agua, el vidrio y los `.crshader` transparentes (`aerial_perspective.glsl`). Viaja en `GpuLights::fog_range.z`.
- **Adaptación del ojo** (`exposure_adaptation`, 1 = como antes). De día, la exposición automática solo compensa esa parte de lo que falta para llegar al gris medio. Lo claro se compensa entero y la noche sigue con su rodilla. `GpuExposurePush` pasa de 36 a 40 bytes.
- Los volúmenes mezclan la sección con su casilla `override_physical` (`kPostPhysical`); los presets de antes no la tocan. Claves de `Graphics::setPost`: las cuatro de arriba.

### Preset Fotorrealista
- **Fotorrealista** (componente Post-procesado, menú de presets). Lleva:
  - toda la Luz física: perspectiva aérea 1,5 y adaptación 0,75;
  - AgX Punchy sin gradación encima (contraste y saturación 1, sin vibrance, temperatura ni LUT);
  - bloom de lente con umbral 0 y 0,03;
  - viñeta 0,15 y grano 0,015;
  - destello de lente 0,15;
  - sin niebla por altura (la pone la perspectiva aérea);
  - polvo de aire limpio (0,0008, anisotropía 0,7);
  - exposición automática de −5 a +2,5 EV.

  Cumple las medidas de un día despejado: el sol de mediodía ilumina unas 4,4 veces más que el cielo.

  Coste medido con una RTX 4060 Ti (1455×651 con DLAA, la misma imagen con el juego en pausa, con y sin el preset):
  - Mundo de día: de 11,3 a 11,8 ms de GPU, nubes volumétricas del Sky incluidas (la foto HDR las tapaba).
  - Mundo al atardecer: de 11,6 a 12,1 ms.
  - Mundo de noche: de 11,0 a 11,3 ms.
  - Una arena sin nubes: 10,0 ms con y sin el preset.
  - Los FPS los marca la CPU y varían igual con y sin el preset.

### Sombras de la vegetación (configuración gráfica)
- **`foliage_shadows`**: los árboles de la Vegetación hacen sombra o no, encima de la casilla de cada Foliage. Apagadas, las cascadas dejan de redibujarse por el viento.
- **`foliage_shadow_lod`**: hasta qué nivel de detalle hacen sombra los árboles.
  - 0 = lo de siempre.
  - 1 = también los de detalle medio.
  - 2 = todos.
  - Con 1 y 2, nunca más allá del alcance de las sombras del sol más un 40 % (`scene/FoliageShadow.h`).
  - Con las sombras lejanas activas no hace falta: todos los árboles que tapan el sol hacen sombra.
- **`foliage_shadow_cap`** (lectura): ese tope en metros.
- **`grass_shadows`**: auto-sombra y oclusión de la hierba.

Las tres se aplican al momento, salen en `Graphics::getAll()` y se guardan en el `.ini` de la configuración gráfica. En el renderer: `setFoliageShadowOptions`, `setGrassShadowsEnabled`.

### Animación: clips por nombre
- **Un estado que nombra su clip solo por nombre ya no sale en pose T** si el clip es un `.cranim` del proyecto que el modelo no trae. Antes, ese nombre solo se buscaba entre los clips de dentro del modelo y los `.cranim` que otro controlador hubiera añadido por su UUID. Un `.cranim` nuevo nombrado así daba la pose de reposo para siempre, también al reiniciar el editor.
  - Ahora, si el modelo no tiene ese nombre, se usa el `.cranim` del proyecto que se llama así (nombre de archivo sin extensión; si hay varios, el primero, con un aviso en la consola).
  - Se precarga con el resto del controlador.
  - Mientras se lee, el estado y `crossFade` esperan con la pose actual.
  - Vale para estados, hijos de Blend Tree, capas, clips de referencia, montages, Motion Matching y el Animator sin controlador.
- **`anim.clips.ProjectFirst`** (CVar guardada, apagada por defecto). Si el modelo y un `.cranim` del proyecto se llaman igual, manda el `.cranim`. Así se ve un clip editado fuera del modelo sin reimportar el modelo. Mientras se lee, suena el del modelo.

### Vegetación: claros con el origen flotante
- **Los claros de un Foliage ya no se corren lejos del origen.** Se guardan en coordenadas absolutas, las de la escena, y nadie los mueve con el origen flotante. Aun así, la siembra les sumaba el origen. En cuanto un bosque se sembraba con el origen corrido (teselas que entran por streaming, o *Continuar* una partida lejos), los claros de caminos, pueblos y cuevas quedaban desplazados y salían árboles en los caminos. Ahora se usan tal cual. El generador de pueblos del editor los guarda en absolutas aunque el origen esté corrido.

### Scripts de C++
- **`script.cpp.ReloadInPlay`** (activa por defecto, guardada en `ProjectSettings/CVars.json`). Apagada, lo que se guarda en Play se compila al parar, como el *Recompile After Finished Playing* de Unity. *Compilar ahora* y `cpp_compile` siguen compilando al momento.

### Cambios a tener en cuenta
- **Las escenas se ven más oscuras de lejos**, y es lo correcto: lo que estaba a más de 100 m recibía el sol aunque tuviera un monte delante. Si una escena contaba con esa luz, sube la luz ambiente o la GI, o quita *Sombras lejanas* en la luz direccional.
- **`shadow_distance` de cada Vegetación** y `foliage_shadow_lod` solo cuentan sin sombras lejanas (modo compatible, móviles o `far_shadows` apagado).
- **Los árboles se giran en 16 rumbos** (antes, en cualquiera), para que su sombra sea exacta: en una escena que ya existía, cada uno gira 11 grados como mucho.
- **Con el path tracing en tiempo real**, los mapas de sombras del sol bajan a 2048 como mucho: solo los leen el aire, el agua y los vidrios.
- **El cielo físico no usa la foto HDR**: tampoco para la luz ambiente ni para los reflejos. Una escena pensada para su foto (por ejemplo, un cielo cubierto) cambia de cara al ponerlo.
- **La perspectiva aérea no llega a las nubes volumétricas ni al path tracing de referencia**, y mide la altura sin el origen flotante.
- **Las ondas del agua al moverse son de centímetros** (antes, de decímetros). Si un juego quiere más, *Ondas al moverse* sube hasta 3.
- **Lo que flota ya no bota y lo ligero flota más alto que lo pesado**: cuenta la masa y el volumen. Con *Empuje* se ajusta. La corriente de un río arrastra más.
- **Dentro de las barcas no se dibuja el agua.** Para una hundida a propósito, quita *Barcas sin agua dentro*.
- **Las olas del mar se achican cerca de la costa**, y *Espuma de orilla* (`shore_foam`) ya no pinta una banda blanca de ese ancho: 0 la quita, desde medio metro sale toda, y en rocas, postes y cascos la orla llega a medio metro como mucho.
- **El agua refleja los montes y los árboles lejanos**, no solo el cielo: un lago entre montes sale más oscuro que antes.
- **Salen plantas entre la hierba** (mezcla *Automática*). Para dejar solo la hierba: *Mezcla* = *Solo hierba*. Donde está pintada su capa, el suelo lejano también es prado.
- **Con la cámara dentro del mar** el agua cuesta unas 7 décimas de milisegundo más (la superficie se ve de verdad y no de un color plano). En una piscina o un lago cuesta menos.
- **`density` y `max_distance` de la hierba** son las del perfil Alto: en Bajo hay menos briznas y llegan hasta unos 45 m.

### Falta probar
- **En una GPU AMD o Intel**: el path tracing en tiempo real necesita una NVIDIA RTX; lo demás está probado en una RTX 4060 Ti, también en el modo compatible y en el perfil Bajo.
- **En el editor, a mano**: el preset Fotorrealista en escenas de interior y con el ciclo de día y noche.
- **En un móvil Android** con Vulkan completo.
- **Linux**: esta versión sale solo para Windows.

## 3.1.3

**El agua reacciona al jugador.** Las ondas y estelas del agua solo las hacían los colliders, los Rigidbody y los agentes de navegación: un personaje movido con un **CharacterController** cruzaba ríos y lagos sin mover el agua. Ahora su cápsula salpica al caer y deja estela al andar o nadar. Además, cada agua elige **qué capas la mueven**. Las escenas, prefabs, `.crdata` y juegos de antes cargan igual: por defecto, todas las capas mueven el agua.

### Agua
- **CharacterController en las olas interactivas.** Cuenta su cápsula vertical (`height`, `radius`, `center`), como la de un CapsuleCollider: salpica, deja estela y, quieto dentro del agua, hace rebotar las ondas.
- **Capas que lo mueven** (`WaterBody::ripple_layers`, grupo Física del componente Agua): máscara de capas (`EntityInfo::layer`). Solo las entidades de esas capas hacen ondas o sirven de obstáculo en esa agua. Por defecto, todas (`0xFFFFFFFF`).

### Falta probar
- **En el editor, a mano**, en Play con un personaje: la estela y la máscara de capas.
- **En un móvil Android** con Vulkan completo.
- **Linux**: esta versión sale solo para Windows.

## 3.1.2

Niebla y polvo a tu medida, y arreglos de render. **El post-procesado tiene distancias para el polvo y la niebla** ("desde" y "hasta"): lo cercano puede quedar nítido mientras el horizonte sigue velado. **La niebla ya no se llena de manchas negras con la GI encendida.** **El terreno visto por debajo es una superficie**, sin la rejilla de paredes que dejaban los faldones. Y un preset nuevo de post-procesado, **Épico**. Las escenas, prefabs, `.crdata` y juegos de antes cargan igual y se ven igual: las distancias nuevas valen por defecto lo que el motor usaba hasta ahora.

### Niebla y polvo con distancias
- **Polvo: desde / hasta (m)** (`volumetric_min_distance`, `volumetric_max_distance`; por defecto 0 y 60 m, el tramo fijo de antes). El polvo de la luz volumetrica solo existe en ese tramo del rayo, con cada borde fundido en un 10 % del tramo (sin un plano de corte). Sin volúmenes de niebla, el rayo solo recorre ese tramo, así que todos sus pasos caen donde hay polvo. El volumen de niebla de lo transparente (froxels) usa el mismo tramo. El rayo llega hasta 500 m (antes, 250 m y solo para alcanzar los volúmenes de niebla).
- **Niebla: desde / hasta (m)** (`fog_min_distance`, `fog_max_distance`; por defecto 0 y 0 = sin límite). La niebla por altura empieza a acumularse en "desde" y deja de hacerlo en "hasta", con la misma integral exacta de siempre (se integra desde ese punto del rayo). La aplican lo opaco, el agua, el vidrio y los `.crshader` transparentes. `GpuLights::fog_range` lleva el tramo a los shaders.
- Los volúmenes de post-procesado mezclan las cuatro distancias. "Niebla: hasta" en 0 (sin límite) no se mezcla con un número (pasaría por una niebla cortada a pocos metros): cambia al cruzar la mitad.

### Arreglos
- **Manchas negras sobre la niebla con la GI encendida.** El color de la niebla se oscurece donde el aire no ve el cielo (interiores, calles estrechas), y para eso usaba la visibilidad del cielo de la GI de pantalla en el punto que se mira. Esa visibilidad es la del punto, no la del aire de delante, y tiene huecos (siluetas, rayos que chocan con el terreno de al lado): en la niebla lejana la ponían casi a negro a manchas. Ahora solo pesa en el aire cercano y se desvanece entre 6 y 40 m.
- **El terreno visto por debajo.** Cada trozo del terreno cuelga un faldón para tapar las grietas entre LODs, de dos celdas más el 2 % de la altura máxima: en los trozos lejanos, muchos metros. Como el terreno se dibuja por las dos caras, desde abajo se veía una rejilla de paredes gruesas. Con la cámara por debajo de la superficie (altura del terreno en su posición, o la del borde más cercano en las teselas vecinas de un `TerrainGrid`), los faldones no se dibujan y solo se ve la superficie. Las sombras no cambian.

### Preset Épico
- **Épico** (componente Post-procesado, menú de presets): luz de paisaje grande. AgX, colores lavados y cálidos (saturación 0,82, sin vibrance, `lift` para que las sombras no lleguen al negro, `gain` cálido), bloom ancho solo en lo que brilla (umbral 1,1), exposición automática lenta y con un rango corto, rayos de sol, polvo hacia el sol (anisotropía 0,78, hasta 120 m) y niebla que empieza a 40 m.

### Cambios a tener en cuenta
- **Desde abajo, el terreno ya no tapa con sus faldones las grietas entre LODs.** Son finas, pero mirando hacia arriba se puede ver alguna rendija entre trozos de distinto nivel.
- **"Polvo: hasta" más lejos alarga los rayos con los mismos pasos** (`volumetric_steps`), así que los tramos son más gruesos y las sombras dentro del polvo, menos precisas.
- **Linux**: esta versión sale solo para Windows.

### Falta probar
- **En el editor, a mano**: las distancias nuevas, el preset Épico, la niebla con la GI y el terreno visto por debajo.
- **En un móvil Android** con Vulkan completo.
- **Linux**.

## 3.1.1

Arreglo de la 3.1: **los modelos ya no parpadean al acercarte o alejarte**. En las GPU con mesh shaders, cada cambio de LOD de un modelo estático importado lo dejaba lleno de huecos que se rellenaban en un tercio de segundo; ahora pasa de un nivel a otro con el fundido de siempre. Además, los LODs llevan histéresis (un modelo a la distancia justa de un cambio ya no salta de nivel en nivel), los personajes también funden y un modelo sin texturas ya no se vuelve a subir a la GPU con el streaming de texturas. Las escenas, prefabs, `.crdata` y juegos de antes cargan igual.

### Cambios de LOD sin parpadeo
- **El fundido de LOD con mesh shaders**: al cambiar de nivel, el que entra se dibuja con una trama que se llena en 0,35 s y el que sale con la complementaria, y el TAA lo promedia en un fundido. En los lotes por mesh shaders (los modelos estáticos importados, que van en clusteres, en las GPU con `VK_EXT_mesh_shader`) el nivel que sale no entraba, porque se creía que su pipeline no recortaba, pero el que entra sí se recortaba (la pipeline de mesh shaders usa `skinned.frag` con `kAlphaCutout`). El modelo se quedaba sin la mayor parte de su superficie y se rellenaba durante 0,35 s en cada cambio. Ahora el nivel que sale va en el mismo lote con sus meshlets y su hueco (`lod_fade_slot`), y entre los dos cubren cada píxel una vez.
- **Histéresis** (`kLodHysteresis`, 0,85): un nivel más simple solo entra cuando su error en pantalla baja del 85 % del permitido (alrededor de un 18 % más lejos que el cambio); uno con más detalle, en cuanto el actual se pasa del error. Solo en la vista principal (la segunda vista del editor y las Render Textures eligen sin ella) y no en las sombras. Con la cámara parada a la distancia de un cambio, o con un zoom que va y viene un poco, el modelo ya no salta de un nivel a otro.
- **Un fundido que vuelve atrás** (acercarte y alejarte antes de que termine) sigue desde donde iba y con la trama invertida, así que cada nivel conserva sus píxeles; antes empezaba otro desde cero y el modelo saltaba. Si cambia a un tercer nivel antes de la mitad del fundido, sale el nivel que más se veía.
- **Personajes**: los modelos con esqueleto también funden al cambiar de LOD (antes, salto seco), salvo el arma en primera persona y los que se desvanecen con fundido suave. Los dos niveles comparten los huesos y el registro de su hueco; el dibujo del nivel que sale lleva `GpuSkinnedPush::kFlagLodFadeOut` y se queda con la parte complementaria de la trama.
- El registro por instancia (`GpuLightmapRecord`, 16 bits altos de `emission`) lleva el avance del fundido en 14 bits, la trama invertida en el bit 14 y el nivel que sale en el 15 (`lodFadeDiscard` en `lightmap_common.glsl`).
- **Streaming de texturas**: un modelo sin texturas ya no se vuelve a subir entero a la GPU (mallas y meshlets) cada vez que su tamaño en pantalla cruza un umbral del detalle de texturas, que no le cambia nada. Los fundidos ya no se saltan cuando un modelo se acaba de volver a subir.
- `VulkanRenderer::lodFadeCount()`: los fundidos de LOD en curso.
- `cramion_render_bench --lod-zoom`: aleja la cámara de una esfera de 36 864 triángulos (en clusteres, con 5 LODs automáticos) de 2,5 a 30 m y vuelve. Después va y viene alrededor de la distancia del primer cambio de nivel (±25 % cada 6 frames), así que los fundidos se dan la vuelta a medias. Lo hace sin LODs y con ellos, y cuenta en cada frame los huecos: los píxeles de la esfera sin LODs que con LODs dejan ver lo de detrás. Falla (código 5) si algún frame pasa del 2 %. Con `--skinned`, la esfera es un personaje.
- **Medido** en una RTX 4060 Ti con mesh shaders: antes, en cada uno de los 8 cambios de nivel del recorrido faltaba entre el 46 % y el 69 % del modelo, y 71 de los 480 frames pasaban del 2 %. Ahora, en 630 frames con 32 fundidos, el peor tiene un 0,002 % de huecos y ninguno pasa del 2 %. Con TAA y sin mesh shaders (`CRAMION_NO_MESH=1`, que ya estaba bien), 0 %. El personaje: 34 fundidos y 0 % de huecos. Validación de Vulkan sin errores.

### Cambios a tener en cuenta
- **Un modelo pasa a un nivel más simple algo más lejos que antes** (la histéresis), así que en escenas con muchos objetos a la distancia de un cambio se dibujan algunos triángulos más. El error máximo (`lod_pixel_error`) sigue mandando para volver al detalle.
- **Durante un fundido (0,35 s) se dibujan los dos niveles**, ahora también en los personajes y en los lotes por mesh shaders. `CRAMION_LOD_FADE=0` sigue quitando el fundido (salto seco).
- **Linux**: esta versión sale solo para Windows.

### Falta probar
- **En el editor, a mano**, con modelos importados de verdad (el zoom con la rueda en la vista Escena).
- **En un móvil Android** con Vulkan completo. El modo compatible no tiene fundidos, como antes.
- **Linux**.

## 3.1.0

Tres mejoras de rendimiento. **Recargar C++ tarda segundos**: solo se compila lo que cambió, en paralelo, y el editor compila con menos optimización que el juego exportado; llegan también el **modo Depurar**, **Adjuntar depurador** y el **Inspector en vivo** de los `Property<T>` en Play. **El hilo principal trabaja la mitad en escenas con miles de objetos**: la física y RenderSync ya no recorren lo que está quieto y la lista del render se reparte entre hilos, sin cambiar lo que se ve. Y **el juego exportado lee sus assets directamente del `.crpack`**, sin descomprimirlo al primer arranque, también dentro del APK en Android. Las escenas, prefabs, `.crdata`, mundos y juegos de antes cargan igual; lo que sí cambia está en *Cambios a tener en cuenta*.

### Recarga rápida de C++: solo lo que cambió y en paralelo
- **Solo se compila lo que cambió** (`scripting/CppBuild.h`): cada `.cpp` se compila en su propio proceso a un objeto en `Library/CppScripts/obj/<config>/` y se reutiliza mientras no cambie nada de lo que entra en él: el contenido del `.cpp` y de cada cabecera que incluye (el archivo de dependencias del propio compilador: `-MMD -MF` en clang y g++, `/sourceDependencies` en MSVC), los flags, el compilador y su versión y el SDK. Una cabecera cambiada recompila solo los `.cpp` que la incluyen (directamente o a través de otras). Cuenta el contenido, no la fecha: guardar sin cambios no recompila ni recarga (*Sin cambios: sigue la DLL*). Borrar o renombrar un `.cpp` o un `.h` también lanza la compilación (antes no se veía hasta el siguiente cambio). Después se enlaza la DLL (lld con el clang incluido).
- **En paralelo y sin trabar el editor**: `script.cpp.Jobs` procesos a la vez (0 = los núcleos menos uno, sin pasar de uno por cada 1,5 GB de memoria), con prioridad baja y en un Job Object de Windows: cancelar o cerrar el editor los mata a todos, también el clang que lanza el `clang++.exe` de llvm-mingw. Los `.cpp` que más tardaron la vez anterior empiezan antes.
- **Nada viejo se cuela en la DLL**: la lista del enlace sale de las fuentes de ahora (un `.cpp` borrado sale de la DLL y su objeto se borra); un objeto solo vale con su registro, que se escribe cuando el compilador terminó bien y el objeto ya está en su sitio (se compila a un temporal y se renombra); si un archivo cambia mientras se compila, ese objeto se recompila la vez siguiente; cada juego de flags tiene su carpeta (se guardan las tres últimas). La DLL se enlaza a un temporal y se mueve a su sitio.
- **Cabecera precompilada**: `cramion/Script.h` se precompila una vez por juego de flags (clang, `-include-pch`) y la usan los `.cpp` cuya primera directiva lleva a ella (directamente o por su propia cabecera, como la plantilla de un script nuevo). `script.cpp.PrecompiledHeader` la apaga. Con MSVC y g++ todavía no hay cabecera precompilada.
- **Cancelar compilación** en la barra del editor de código: los procesos del compilador mueren y sigue la DLL anterior. El estado dice por dónde va (*Compilando (12/55 archivos)*, *enlazando*) y, al terminar, cuántos se compilaron y cuántos salieron de la caché. El tiempo máximo de la compilación (30 min) sigue igual.
- **El editor compila con `-O1` y la depuración solo de líneas** (`script.cpp.EditorOptimization`: 0, 1 o 2; con 1 y 2, `-gline-tables-only`: pila y puntos de ruptura, sin variables): en Horizonz, un 30 % menos de CPU y casi la mitad de memoria que `-O2 -g` (con clang, `-O1` casi no compila más rápido que `-O2`; lo que pesa es la depuración completa). **El juego exportado se compila siempre con `-O2`** y la depuración completa, en su propia carpeta (`Library/CppScripts/export`, con su caché) y sin tocar la DLL del editor. `script.cpp.Optimize = false` sigue siendo `-O0` en el editor. Cambiar el nivel (o el modo Depurar) vuelve a compilar solo.
- **Modo Depurar** (`script.cpp.Debug`, en *Configuración del motor > Compilación* y en la ventana de depurar): `-O0 -g`. **Sin tiempo máximo con un depurador conectado**: mientras haya un depurador en el proceso de los scripts (o en el propio editor), una llamada no se corta por `script.cpp.TimeoutMs` (solo se mira al pasarse del tiempo: sin depurador no cuesta nada). En Linux, con el modo Depurar, el proceso de los scripts deja que se le conecte un depurador aunque Yama solo lo permita al padre.
- **Adjuntar depurador** (barra del editor de código y *Configuración del motor*, en Play): escribe `.vscode/launch.json` en la carpeta del proyecto con el PID del proceso de los scripts y la carpeta de los símbolos (`.pdb`): una configuración de CodeLLDB (`lldb`, attach por PID), una de Visual Studio (`cppvsdbg`, `processId`, `symbolSearchPath`) y otra que pregunta el proceso (`${command:pickMyProcess}`). Las configuraciones que ya tuvieras se conservan; un `launch.json` que no se puede leer se guarda antes como `launch.json.bak`. Una ventana explica cómo usarlo en VS Code y en Visual Studio.
- **Inspector en vivo**: en Play, el Inspector del *C++ Script* del objeto seleccionado enseña sus `Property<T>` tal como están en el script ahora, unas veces por segundo (`script.cpp.LiveInspectorHz`, 5; 0 lo apaga), y lo que se cambie ahí le llega al script en marcha al momento. Solo se lee el objeto seleccionado (sin selección no cuesta nada) y leer no llama a nada del script. Va por un mensaje nuevo del proceso de los scripts (`Op::Properties`) y una exportación nueva de la DLL (`cramion_properties`); con las DLL de un SDK anterior, el Inspector enseña lo de siempre.
- **Al abrir el proyecto se carga la DLL de la última compilación** (`Library/CppScripts/build.json`, con su nivel, cuándo empezó y qué archivos vio), no la más nueva de la carpeta. Un `.cpp` guardado mientras compilaba o un archivo borrado con el editor cerrado la vuelven a compilar.
- **MCP**: `cpp_compile` y `cpp_compile_status` devuelven también `compiled`, `reused`, `unchanged`, `cancelled` y `optimization`; sin cambios no se recargan los scripts.
- `cramion_cppbuild_bench`: mide la compilación de un proyecto (en frío, sin cambios, tocar, un `.cpp`, una cabecera) por nivel de optimización, y la de antes (`--antes`).
- Linux: un clang elegido a mano (`script.cpp.Compiler` o `CRAMION_CXX`) ya no se toma por g++ ("clang++" contiene "g++"). El servidor dedicado compila los scripts con `-O2`, como el juego exportado.
- **Medido en Horizonz** (54 `.cpp` y 75 000 líneas, con el clang incluido y 5 procesos): cambiar un `.cpp` pasa de recompilarlo todo (745 s, más de 12 minutos) a **10,6 s** con el nivel del editor (6,4 s con `-O0`); guardar sin cambios, 0,2 s; cambiar una cabecera que incluyen 29 `.cpp`, 99 s (48 s con `-O0`). La DLL de `-O2` incremental es la misma que la de antes, instrucción a instrucción (mismo tamaño, exportaciones y desensamblado). En PuertoEsmeralda (8 `.cpp`), todo en frío pasa de 94 a 21 s.

### El hilo principal en escenas con miles de objetos
- **Física**: los pasos solo recorren los cuerpos que se mueven (dinámicos y cinemáticos), no los miles de estáticos. En Play, los colliders que no cambiaron (misma forma, capa y matriz) se descartan en varios hilos antes de sincronizar el resto en el orden de siempre (`physics.ParallelSync`), y la lista de colliders se guarda mientras no cambie la estructura del mundo (antes se juntaba y se ordenaba en cada frame).
- **RenderSync**: los componentes de cada actor se leen de sus pools (antes, una búsqueda del pool por consulta, una docena por objeto y frame) y el estado de animación de cada entidad va por un índice en vez de una tabla hash. Los actores sin esqueleto, tela ni root motion (props, edificios) pasan a la lista del render en varios hilos (`anim.ParallelActors`); los demás siguen en serie y en su orden. Las ondas del agua guardan su lista de candidatos y descartan en paralelo lo que está lejos de la cámara.
- **Render**: la lista de actores (`updateActors`) se hace por tramos de 256 en varios hilos y se junta en orden (los lotes salen como antes); un lote del culling en GPU cuya caja cae entera fuera de la vista ni se graba (la GPU no dibujaría ninguno de sus clusters); los huesos del frame anterior, la subida de los huesos y los registros de lightmap por dibujo se reparten entre los hilos (`jobs.RenderParallel`).
- **Insights**: zonas nuevas dentro del render (`Lista de actores` con sus pasos, `Huesos del frame anterior`, `Huesos a la GPU`, `Registros por dibujo`, `Lotes y clusteres`, `Esperar a la GPU (fence)`, `Grabar comandos` con una zona por pase y `Presentar (presentKHR)`), de la física (`Comprobar colliders (hilos)`, `Antes del paso`, `Jolt (Update)`, `Despues del paso`, `Escribir transforms (fisica)`), de RenderSync (`Indice de actores`, `Olvidar animadores`) y de las ondas; contadores `Actores en paralelo` y `Actores movidos (en serie)`.
- **Player**: `--cvar nombre=valor` (se puede repetir; no se guarda), `--profile archivo.crtrace`, `--profile-frames n` y `--profile-at s` para medir el juego sin el editor, y `--shot archivo.png` con `--shot-at s` para guardar lo que ve la cámara del juego (el mismo dibujado, a una Render Texture) y comparar la imagen. `CramionCore/tools/crtrace_arbol.py` escribe el árbol de zonas de una captura (media por frame, tiempo propio, máximo y llamadas; con `--hilos`, también los trabajadores).
- **Medido con PuertoEsmeralda** (30 000 entidades, ~15 800 actores) en un Ryzen 7 5700X y una RTX 4060 Ti, frente a la 3.0.2 en la misma ronda (pasadas alternadas, misma carga y resolución fija): el hilo principal baja de 96 a 52 ms (**de 10 a 19-20 FPS**) y la física, de 22 a 5 ms; con solo dos hilos trabajadores, de 99 a 60 ms (de 10 a 17 FPS). Grabar la geometría pasa de 14 a 0,8 ms y la lista de actores, de 19 a 10 ms. La imagen es la misma (comparada con `--shot`).

### Paquete sin descomprimir (modo directo)
- **El juego exportado lee los assets del `.crpack` en su sitio**: el primer arranque no espera a descomprimir y el disco no guarda el juego dos veces. Cada archivo sale del paquete cuando se lee, verificado con su XXH64 (los grandes, por trozos, bloque a bloque con las sumas CRPX de la 3.0), desde varios hilos a la vez. En Android se lee dentro del APK (va sin comprimir en el zip) o del OBB.
- **Capa de archivos virtual** (`CramionFX/core/Vfs.h`): `vfs::ifstream`, `exists`, `file_size`, `directory_iterator`... que miran primero el paquete montado y después el disco. Todas las lecturas del runtime pasan por ella: escenas, prefabs, modelos (también los que lee assimp), texturas e imágenes (stb desde memoria), sonidos (miniaudio con un `ma_vfs` que lee del paquete, también la música por trozos), terrenos, mundos de bloques, navegación, horneados, decals, scripts visuales, localización, DataPacks y mods.
- Lo que necesita un archivo de verdad (los vídeos para FFmpeg y Media Foundation, un `.datapack` que viene dentro del juego) se saca a disco la primera vez que se usa, verificado, y se reutiliza mientras el paquete no cambie.
- **`pack.Mode`** (`directo` por defecto / `extraer`), `pack_mode=` en `game.ini`, la variable de entorno `CRAMION_PACK_MODE` y, en *Configuraciones de compilación*, **Leer el paquete** (*Directo* / *Extraer* / *Directo siempre*).
- **Si el paquete no se puede abrir o montar, el juego vuelve solo al modo extraer** (lo de la 3.0) y lo dice en el registro. Si una lectura falla (paquete dañado, error de disco) se apunta y el siguiente arranque descomprime ese paquete; con un paquete nuevo vuelve a probar el modo directo. Al pasar de un modo a otro, lo descomprimido antes se aparta y se borra en segundo plano.
- **Scripts que leen la carpeta de datos del juego** (`Games/<juego>`): al exportar con *Directo*, si algún script de C++ del proyecto parece leerla por su cuenta (en modo directo no tiene los assets), el juego se exporta con *Extraer*, como hasta la 3.0, y el resumen lo dice. *Directo siempre* no mira los scripts (solo avisa).
- Los paquetes de antes de la 3.0 (sin sumas) se leen en su sitio con el checksum de zstd de cada archivo. Un juego ya exportado sigue con su reproductor de siempre; si se actualiza al de la 3.1, su carpeta descomprimida se aparta y se borra sola.
- `cramion_pack_tool <proyecto> <carpeta>`: exporta para Windows sin abrir el editor, con el mismo paquete que *Exportar juego* (el código de la exportación está ahora en `CramionEditor/src/ExportPack.cpp` y lo usan los dos).
- La base de assets lee las cabeceras de los assets en varios hilos al abrir el proyecto o el juego (también en el editor).
- Las UV de lightmap de un `.crbake` dentro del paquete se leen de una vez (200 piezas: de 3,2 s a 0,8 ms).
- **Medido con PuertoEsmeralda** exportado (paquete de 116 MB, 1,45 GB sin comprimir): el primer arranque llega a la escena en **12,4 s** frente a 17,7 s en modo extraer (5,3 s antes) y los siguientes, unos 0,5 s antes. El juego ocupa **1,45 GB menos** en disco. Montar el paquete: 0,02 s.

### Arreglos
- **Poses en paralelo** (`anim.ParallelPoses`): los hilos trabajadores nombraban las listas `thread_local` del hilo principal y veían las suyas, vacías (con dos poses aplazadas o más, leían fuera de ellas). Ahora van por referencia.

### Cambios a tener en cuenta
- **El editor compila los scripts con `-O1` y la depuración solo de líneas**: corren algo más lentos en el Play del editor que en el juego exportado (`-O2`), y un depurador conectado sin el modo Depurar ve la pila y las líneas pero no las variables (antes, con `-O2 -g`, algunas). `script.cpp.EditorOptimization = 2` compila como el juego (la depuración sigue siendo de líneas); el modo Depurar, con todas las variables. Un fallo que solo salga con `-O2` (comportamiento indefinido) se vería en el juego exportado y no en el Play del editor.
- **Exportar compila los scripts aparte** (`-O2`): la primera exportación tras pasar a la 3.1 compila todo una vez (después, solo lo que cambió).
- **`Library/CppScripts/obj`** guarda los objetos (de 1 a 3 juegos de flags; en Horizonz, 119 MB con el nivel del editor, 244 MB con `-O2 -g` y 363 MB con `-O0 -g`). Se puede borrar sin perder nada (se recompila). Borrarlo también arregla el caso raro de una cabecera nueva en `Assets` con el mismo nombre que una del sistema (`Assets/time.h`), que no recompila nada.
- **C++ del motor**: `CppCompileResult` gana `compiled`, `reused`, `jobs`, `optimization`, `config`, `unchanged` y `cancelled`; `CppScriptSystem` gana `cancelCompile`, `compileProgress`, `editorOptimization`, `compileForExport`, `scriptProcessId`, `debuggerAttached`, `liveValues` y `setLiveValues`.
- **Con el PC muy cargado** (compilando a la vez) el reparto entre hilos puede salir peor que en serie: los trabajadores esperan a que el sistema les dé tiempo. Para comparar, `physics.ParallelSync`, `anim.ParallelActors` y `jobs.RenderParallel` a `false` y la variable de entorno `CRAMION_BATCH_FRUSTUM=0` apagan el reparto y el descarte de lotes. Sin reparto (o con `CRAMION_JOB_THREADS=0`), la lista de actores cuesta algo más que en la 3.0.2 (unos 5-7 ms en PuertoEsmeralda); con dos trabajadores ya sale a cuenta.
- **Juegos exportados con la 3.1**: leen del paquete (*Directo*) salvo que un script lea `Games/<juego>` (ver arriba). Lo que el juego escriba en su carpeta de datos no sustituye a lo que viene en el paquete.
- **El `.crpack` queda abierto mientras corre el juego** (en Windows se comparte la lectura y el borrado, no la escritura): un actualizador que lo reescriba en su sitio con el juego abierto falla; renombrar y reemplazar funciona.
- **Los vídeos y `.datapack` dentro del paquete se sacan a disco la primera vez que se usan**, en el hilo que los pide: con un vídeo grande, la primera reproducción da un tirón (en modo extraer ese coste se pagaba al arrancar).
- **El servidor dedicado sigue descomprimiendo su paquete**.
- **Linux**: esta versión sale solo para Windows.

### Falta probar
- **En el editor, a mano**: el Inspector en vivo, *Adjuntar depurador* con VS Code y Visual Studio, *Cancelar compilación*, exportar; las vistas de Escena y de Juego a la vez, Play/Stop e Insights con el reparto entre hilos.
- **En un móvil Android**: el modo directo dentro del APK, el OBB y el AAB instalado desde Play, y el reparto entre hilos con pocos núcleos (Android compila para arm64-v8a y armeabi-v7a).
- **En la GPU**: decals y un `.crbake` con UV de lightmap en un juego exportado en modo directo; VR y una escena con muchos personajes animados con el reparto entre hilos.
- **Linux**: la recarga rápida de C++ y el modo Depurar (la parte POSIX se comprobó con el clang del NDK, sin ejecutarla).

## 3.0.2

Arreglos de la 3.0: el juego exportado ya no se traba al abrir (una ventana de arranque con el banner y una barra de progreso, y la escena carga en la mitad de tiempo) y DLSS ya no deja la pantalla en negro ni va más lento que sin él.

### El juego ya no se traba al abrir
- **Ventana de arranque en Windows** (`SplashWindow.h`, como la de Unreal): en cuanto se abre el juego sale una ventana pequeña con el banner, el nombre del juego y su versión, lo que se está haciendo («Iniciando Vulkan», «Cargando modelos (412/993)», «Subiendo modelos y texturas a la GPU»...) y una barra de progreso. Va en su propio hilo (GDI+): se pinta y responde aunque el juego esté ocupado. Antes, la ventana del juego aparecía en seguida y se quedaba congelada mientras arrancaba Vulkan, se compilaban los shaders y se cargaba la escena.
- **La ventana del juego aparece cuando ya va fluido**: nace oculta y ya del tamaño con el que se va a ver (`sizeHiddenWindow`: la swapchain y el G-buffer no se rehacen al mostrarla). El juego empieza a correr tapado y la ventana se muestra cuando dos frames seguidos tardan menos de 100 ms, o 3 s después del primero, que es el más pesado (el primer `update` de los scripts, los pipelines y las texturas que se crean al verlos). Hasta entonces los scripts no reciben la entrada del jugador. Antes, el banner se fundía con la escena lista y el primer frame del juego se quedaba congelado a la vista (3 s en PuertoEsmeralda).
- Cerrar la ventana de arranque (Alt+F4, la barra de tareas) cierra el juego. Con `--window` (el mosaico de *Jugar en red*) o la variable de entorno `CRAMION_NO_SPLASH=1` no hay ventana de arranque: el banner sale dentro de la ventana del juego, como antes, ahora con el texto, el porcentaje y la barra de lado a lado. Linux usa siempre ese banner.
- **Android**: el renderizador pinta el banner y la barra en cuanto tiene la swapchain (`VulkanRendererSplash.cpp`: solo copias de imagen, sin shaders), también mientras compila los shaders (la primera vez o tras actualizar el driver, que es lo que más tarda). Antes, la pantalla se quedaba negra. Al terminar, la swapchain se rehace sin el uso de copia, que en algunas GPU de móvil quita la compresión del framebuffer.
- **La escena carga en la mitad de tiempo y sin bloquear**: los modelos los leen los hilos del `AssetManager` (`setLoadThreads`: la mitad de los núcleos, hasta 8, y 4 en Android; antes, un solo hilo de uno en uno). Se suben a la GPU con más hilos de streaming mientras dura la carga (`VulkanRenderer::setLoadingBoost`, `VulkanDevice::setStreamingThreads`; antes, 3). La navegación y los bloques se esperan unos milisegundos por frame en vez de hasta 20 s seguidos (`VoxelSystem::waitUntilReady` devuelve si están listos). Con la ventana de arranque, el bucle de la carga duerme lo que le sobre de 15 ms por vuelta y deja los núcleos a la carga.
- **El presupuesto adaptativo no mide hasta que el juego aparece**: los frames de la carga (tandas de 250 ms subiendo modelos) y los primeros del juego le hacían bajar la resolución antes de empezar a jugar.
- El registro del juego (`%LOCALAPPDATA%/Cramion/Logs`) deja una marca por fase: `[Arranque] Renderizador listo (1920x1009): 3.34 s`, `Modelos leidos`, `Modelos en la GPU`, `Escena lista`, los primeros frames y `Ventana del juego en pantalla`.
- Medido con PuertoEsmeralda (993 modelos) en una RTX 4060 Ti, con el disco en caché: la ventana de arranque sale a los 0,11 s; los modelos se leen en 2,5 s con 8 hilos y se suben a la GPU en 4,6 s (9 s con 3 hilos); la escena está lista a los 14 s (27 s con la 3.0.1 en el mismo PC) y el juego se ve, ya fluido, a los 18 s.

### DLSS: sin pantalla negra y sin ir más lento
- **Pantalla negra con DLSS**: con la resolución al 100 % (DLAA), cuando el presupuesto adaptativo bajaba la resolución interna (al 87 %), la feature de NGX se conservaba y NGX rechazaba cada frame (`0xBAD00005`: el subrectángulo se sale del rango del modo, y DLAA solo admite del 99 al 100 %). La salida no se escribía y la pantalla quedaba negra. Ahora el motor pregunta a NGX el rango de cada modo (`DlssUpscaler::renderRange`, `chooseMode`). La feature se crea con el modo del usuario si admite la resolución interna; si no, con el que la admita y tenga la óptima más cerca (Calidad en vez de DLAA al 87 %), y si ninguno la admite, a la medida exacta. Rehacerla cuesta de 70 a 100 ms y solo pasa cuando la resolución sale de su rango.
- **Si FSR 3 o DLSS no escriben la salida, ese frame lo hace el TAA del motor** (antes quedaba negra o con basura). Si fallan 3 frames seguidos, se queda el TAA hasta que se rehagan los destinos, con el motivo en el estado del escalador. El fallo de NGX se escribe una vez y después cada 600 frames (antes, una línea por frame). El estado dice el modo real («NVIDIA DLSS 4 Calidad»).
- **DLSS más lento que sin él**: a resolución nativa, DLSS es DLAA, que solo hace antialiasing a resolución completa y cuesta más que el TAA (8,1 frente a 7,1 ms en la prueba). Elegir FSR 3 o DLSS desde el juego (`Graphics.set` / `Api::set("Graphics.upscaler", "dlss")`) con la resolución en Nativa pasa ahora a Calidad, como ya hacía el editor.
- La imagen de salida del escalado se crea con uso de destino de copia: NGX la limpia con `vkCmdClearColorImage` y la capa de validación lo marcaba en cada frame.
- Medido con `cramion_render_bench` a 1920 × 1061 en una RTX 4060 Ti: DLAA con el presupuesto al 87 % y al 67 % pasa de imagen negra a verse bien, con 6,50 y 4,48 ms por frame (8,20 ms al 100 %). Los modos fijos y la resolución personalizada del 33, 40 y 47 % siguen igual.
- `cramion_render_bench` gana `--upscaler fsr3|dlss`, `--quality <modo>`, `--budget-level N` (el presupuesto adaptativo fijo en ese nivel) y la comprobación de imagen negra (sale con el código 4).

### Cambios a tener en cuenta
- **El juego empieza a correr unos frames antes de verse** (como mucho unos 3 s después del primero): `start` y los primeros `update` de los scripts pasan con la ventana de arranque delante, y la entrada del jugador no les llega hasta que el juego se ve.
- **`Graphics.set("upscaler", "fsr3")` o `"dlss"`** con la resolución en Nativa la pasa a Calidad. Para DLAA o FSR 3 nativo, `resolution` = `native` después.
- **C++ del motor**: `VoxelSystem::waitUntilReady` devuelve `bool` (si los bloques están listos) en vez de `void`.
- **Falta probar**: el banner de Android se probó en Windows (con la swapchain del PC y las capas de validación, sin errores), no en un móvil. DLSS se probó con `cramion_render_bench` en una RTX 4060 Ti, no en las RTX 20 o 30 ni a 1440p o 4K.
- **Linux**: esta versión sale solo para Windows.

## 3.0.1

Arreglos de la 3.0: las nubes que temblaban, una cámara propia para la IA (MCP) que deja libre la vista del editor y el dominio nuevo del motor.

### Nubes sin temblor
- **El ruido de los rayos de las nubes ya no cambia en cada frame sin un filtro que lo promedie** (`clouds.frag`, `VulkanRenderer::updateUniforms`). Cada rayo empieza en un punto al azar de su primer tramo (sin eso salen bandas) y ese azar cambiaba en cada frame contando con que el TAA lo promediara. Sin TAA (FSR 1, escalado apagado, la segunda vista del editor, las Render Textures, las capturas) se veía temblar, y con la palanca Clouds del presupuesto adaptativo al mínimo (32 pasos) ni el TAA lo tapaba; un cambio de la calidad gráfica reiniciaba el presupuesto y lo arreglaba hasta la siguiente bajada. Ahora el patrón solo cambia con filtro temporal (TAA, FSR 3, DLSS) y 64 pasos o más; si no, es fijo.
- Medido con `cramion_render_bench --clouds --sky` (píxeles que cambian más de 2/255 de un frame a otro con la cámara quieta): sin TAA y 32 pasos, del 35 % al 0,01 %; sin TAA y 128 pasos, del 2,1 % al 0,001 %; con TAA y 32 pasos, del 4,2 % al 0,46 %. Con TAA y 64 o 128 pasos, igual que antes.
- **La sombra de las nubes en el suelo** usa siempre un patrón fijo, pegado a la celda del suelo (31 m) y no al texel del mapa: no parpadea y no cambia al moverse la cámara.
- **El tiempo de las nubes** pasa a doble precisión y vuelve a 0 cada 84 000 s, el mínimo común múltiplo de los periodos del ruido que mueve (sin salto): con el editor abierto muchas horas, el `float` perdía precisión y el movimiento iba a saltos.
- `cramion_render_bench` gana `--sky` (la cámara mira al cielo) y `--cloud-steps N` (pasos por rayo de las nubes) para medirlo.

### La IA tiene su propia cámara (MCP)
- **`screenshot` dibuja desde una cámara de la IA, aparte de la vista del editor** (`EditorApp::mcp_camera_`, una Render Texture que se lee y se guarda en PNG): ya no hay que mover tu vista para que la IA vea algo, y puedes seguir moviéndote, seleccionando y editando mientras trabaja. Al empezar, y al cambiar de escena, copia lo que ve la vista del editor. La posición se guarda en coordenadas absolutas: el origen flotante no la mueve.
- **`set_camera` y `select` mueven la cámara de la IA**, no la tuya: `set_camera` con `position`, `target` y `fov` (grados; `absolute: true` como en las demás herramientas) y `select`, que la encuadra en la entidad como hace F en la vista. Tu vista solo se mueve con `set_camera` `editor: true` o `select` `focus_editor: true`.
- **`screenshot`** acepta `position`, `target` y `fov` (coloca la cámara y captura en una sola llamada), `width` y `height` (1280 × 720 por defecto) y `source`: `camera` (la de la IA, por defecto), `editor` (la vista Escena), `game` (la Camera del juego: en Play, lo que ve el jugador) o `window` (la ventana entera con los paneles, la captura de antes; sin proyecto abierto es la única).
- `editor_state` devuelve la cámara de la IA en `mcp_camera` (posición, dirección y campo de visión); `help` y el manual lo explican.
- Motor: `VulkanRenderer::renderToTexture` devuelve si dibujó (no con la ventana minimizada o redimensionándose), `readRenderTexture(id, imagen)` lee una Render Texture en RGBA8 y `RenderSync::gameCameraView(mundo, vista)` da la cámara del juego sin aplicarla.

### Dominio nuevo: cramion.mantraxstudios.com
- La web, el manual, la Cramion Store, la API de paquetes (`kDefaultRegistry`), la página de novedades del actualizador y los enlaces del editor pasan de `cramion.faset.lat` a **`cramion.mantraxstudios.com`**. El de la 3.0.0 sigue funcionando (es el mismo servidor). Si el Package Manager tenía guardado un servidor oficial de antes (`cramion.faset.lat/api` o el desaparecido `cramion.mantraxtools.store/api`), pasa al nuevo.

### Otros arreglos
- **Las sondas de reflexión con caja activan los arrays de cubos de Vulkan** (`VulkanDevice`): los usaban si la GPU los tiene, pero el dispositivo se creaba sin la característica `imageCubeArray` (fuera del modo compatible, que no los usa). Con las capas de validación salían errores al crear los shaders de iluminación y la vista de las sondas; la especificación no lo permite y el resultado depende del driver. Lo encontró la prueba nueva `cramion_render_bench --rt-check`.

### Cambios a tener en cuenta
- **MCP**: `set_camera` y `select` ya no mueven la vista del editor y `screenshot` ya no captura la ventana salvo con `source: "window"`. Una IA que hacía `set_camera` y luego `screenshot` sigue viendo lo mismo, ahora sin mover tu vista; una que quería capturar paneles del editor (el Package Manager, el Inspector) tiene que pedir `source: "window"`.

## 3.0.0

Junta la tanda del ROADMAP que se preparó para la 2.8.0 (no llegó a publicarse) con la de la 3.0. **Scripts** con corrutinas, `Time.timeScale`, orden de ejecución y dibujo de depuración; **audio** con mezclador, efectos por bus y medidores; **física** con consultas con forma y juntas completas; **animación de juego** con capas, máscaras, root motion, eventos, curvas y montages, y **formas de mezcla** en la GPU; **render** con capas, arma en primera persona, contornos de juego, HDR10/scRGB, NVIDIA Reflex y AMD Anti-Lag 2, LUT `.cube`, sondas de reflexión con caja, GTAO, niebla, orden y OIT en lo transparente, color de vértice y datos por instancia, y terreno con agujeros, capas triplanares y mezcla por altura; **interfaz del juego** con giro y escala, navegación con teclado y mando, máscaras con forma, texto con iconos y enlaces, grupos y tweens; **navegación** horneada con enlaces, áreas con coste y tipos de agente; **red** con RPC por objeto, mensajes no fiables, replicación por deltas y *Jugar en red* desde el editor; **prefabs** anidados y variantes; **assets** con grafo de dependencias, borrado seguro y exportar solo lo usado; un **editor** con selección por recuadro, ajustes al mover, Consola nueva y atajos configurables; **seguridad** con actualizaciones firmadas, el código de los paquetes solo con permiso e integridad de los assets; **Android** con presupuesto de RAM, informes de cierre y texturas ASTC/ETC2; y CTest, CI, sanitizers y fuzzing. El banner del juego llena la ventana (ya no se ven franjas azuladas al maximizar) y la web pasa a **cramion.faset.lat**. Trae también lo que se hizo en el motor para Horizonz 1.0.31 después de la 2.7.1 (mundo de bloques, banner nuevo y el juego que ya no se congela si la GPU se atasca). Lo nuevo va apagado o en su valor neutro por defecto salvo lo que dice *Cambios a tener en cuenta*: las escenas, prefabs, `.crdata`, mundos y juegos de antes cargan igual. Las pruebas de consola pasan, pero **lo visual y las ventanas del editor aún no se han visto en GPU** (ver *Falta probar*).

### Scripts: corrutinas, tiempo del juego, orden de ejecución y dibujo de depuración
- **Dibujo de depuracion desde los scripts** (como `Debug.DrawLine` de Unity; `scripting/DebugDraw.h`): `Debug.drawLine`, `drawRay`, `drawSphere`, `drawBox` (con giro: Quat o Vec3 en grados), `drawArrow` y `drawText` (texto en el mundo), con color (Vec3, `{r, g, b, a}`, `"#RRGGBB[AA]"` o un nombre: `"rojo"`, `"red"`...), duracion en segundos del juego (0 = un frame) y si se ve a traves de la geometria (`profundidad`; el texto, por defecto, a traves). Ademas `Debug.drawClear()` y `Debug.drawEnabled`. En Visual Scripts (nodo de llamada a la API), consola y C++ (`Debug::drawLine(a, b, Color(1, 0, 0), 2.0f)`, con tipos, en `Script.h`).
- En el editor solo se recoge en Play (lo que se dibuja desde la consola fuera de Play no se guarda). Se ve en el **Play del editor**, en las vistas de **Escena y Juego**, y en **CramionPlayer** con la CVar `debug.draw.InGame` (apagada: un juego exportado no recoge nada, coste cero). Va por su propio pase de lineas (`VulkanRenderer::setDebugGeometry`, con prueba de profundidad: lo tapado no se ve); no sale en las RenderTexture ni en las capturas. El texto es una letra de trazos propia (`StrokeFont.h`), de alto constante en pixeles.
- Tope de primitivas vivas: `debug.draw.MaxLines` (65536 segmentos; una esfera son 72) y `debug.draw.MaxTexts` (512); lo que pasa se descarta con un aviso por partida. Grosor: `debug.draw.LineWidth` (2 px). Lo dibujado envejece al empezar cada frame (solo una vez dibujado: lo de `fixedUpdate` tambien se ve) y se borra al parar.
- **Corrutinas y temporizadores en los scripts de C++** (`cramion/Coroutine.h`, como Unity): `startCoroutine(tarea())` con `Task<>` / `Task<T>`, `co_await waitSeconds(s)` (tiempo del juego), `waitSecondsRealtime(s)`, `waitFrames(n)`, `nextFrame()`, `waitUntil(f)`, `waitWhile(f)`, `co_await otraTask()` (con resultado: `int n = co_await contar(3)`) y `co_await coroutine` (esperar a otra en marcha). `stopCoroutine`, `stopAllCoroutines`, `Coroutine::running()`. Temporizadores: `invoke(fn, segundos)`, `invokeRepeating(fn, retraso, intervalo)`, `cancelInvoke`, `isInvoking`. Se paran solas en `onDisable` (desactivar el script o su objeto) y en `onDestroy`. Se reanudan una vez por frame tras todos los `update()` y antes de los `lateUpdate()`; una espera puesta en un frame se mira desde el siguiente. Una excepcion dentro de una corrutina sale en la Consola y para solo esa corrutina. `cramion/Test.h` sigue con su `Test::Task` (sin cambios).
- **Orden de ejecucion determinista de los scripts de C++** (como Script Execution Order de Unity; `scripting/ScriptOrder.h`): por prioridad de la clase (menor = antes; `static constexpr int kExecutionOrder = -100;` en la clase o los ajustes del proyecto con la CVar `script.ExecutionOrder` = `"Jugador=-100; Camara=50"`, que pisa a la clase) y, a igual prioridad, por orden de creacion. Vale para awake/onEnable/start/update/lateUpdate/fixedUpdate/onDisable/onDestroy y es el mismo en el editor, el juego y el servidor dedicado. Antes iban en el orden de una tabla hash. `script.cpp.StableOrder = false` vuelve al orden de antes.
- **Time.timeScale** (como Unity; `scripting/GameTime.h`): una escala del tiempo del juego para todo el motor (0 a 100; 1 por defecto). `Time.timeScale` (lectura y escritura), `Time.unscaledDeltaTime` y `Time.unscaledTime` en la API (Visual Scripts, consola) y en C++ (`Time::timeScale()`, `Time::setTimeScale(0.5f)`, `Time::unscaledDeltaTime()`, `Time::unscaledTime()`). La siguen la fisica (y `fixedUpdate`, que sale de sus pasos), los scripts (`Time.deltaTime`, `Delay`, `waitSeconds`, `invoke`, Set Timer), la animacion (RenderSync), las particulas, los efectos (VFX), los fluidos, el 2D, el fuego, las splines, la navegacion, las multitudes, las claves, las cinematicas, las repeticiones, el agua y las senales del mundo de bloques y el video con reloj "Game Time". No la siguen la interfaz, la camara orbital y la del editor, el Profiler, `waitSecondsRealtime`, la red (envios y suavizado van con el tiempo real) ni el audio, salvo con la CVar `time.ScaleAudio` (el tono x la escala). Por defecto 1: nada cambia. El editor la vuelve a 1 al entrar y salir de Play. Igual en el Play del editor, CramionPlayer y el servidor dedicado.
- **Corrutinas en Visual Scripts / Blueprints**: nodos nuevos **Wait Frames** (N frames; 1 = `nextFrame`, 0 sigue sin esperar), **Wait Until** (sigue cuando la condicion se cumple; la mira cada frame) y **Delay (tiempo real)** (sin Time.timeScale), con la misma maquinaria que `Delay` (latentes: no valen en funciones ni en el Construction Script). `invoke` / `invokeRepeating` ya existian como **Set Timer** / **Clear Timer**.
- **Orden de ejecucion tambien en Visual Scripts y Blueprints**: `script.ExecutionOrder` vale tambien para los grafos, por el nombre del `.crgraph` sin extension (`BP_Puerta=-10`): Start, Update, Late Update y Fixed Update. Sin entradas para los grafos, el orden de siempre.
- **Orden de ejecucion en el editor**: Configuracion del motor > *Orden de ejecucion de los scripts*: una tabla con las clases de C++ (con su `kExecutionOrder`, desde que se compilan) y lo que diga `script.ExecutionOrder`, para marcar, cambiar, anadir o quitar prioridades (se guarda en `ProjectSettings/CVars.json`). Y *Tiempo del juego* (la escala, en Play, y `time.ScaleAudio`).
- **Cambiar el orden en Play** reordena tambien lo ya creado (C++ y Visual Scripts) desde el frame siguiente.
- **`nextFrame()` desde un callback o un mensaje** espera de verdad al frame siguiente: el motor manda a la DLL el frame nuevo (evento `Frame`) antes de un callback o de un mensaje si aun no le llego ningun evento de ese frame.
- **Un fallo de hardware dentro de una corrutina o un invoke** (puntero nulo...) desactiva al script dueno de la corrutina, no al que recibio el evento de fin de frame (tambien si la corrutina empezo en un callback o en un mensaje); las demas corrutinas siguen el frame siguiente. En `onAfterReload` (recarga en caliente) el script ya sabe el frame y el tiempo: lo que relanza ahi cuenta desde ese frame. Tras cualquier fallo de hardware el planificador de corrutinas queda en pie. Ademas, parar una corrutina que esta a medias (desde una corrutina que ella empezo, o desde la condicion de `waitUntil`) ya no la destruye mientras corre.
- **Dibujo de depuracion en su propio pase**: en la vista de Escena con Play, `Debug.draw*` ya no se mezcla con los gizmos: conserva su grosor (`debug.draw.LineWidth`) y lo tapado se oculta. El gizmo de mover/rotar/escalar sigue encima de todo.
- **Texto de depuracion**: minusculas en versalitas (se distinguen de las mayusculas) y tilde, enie y dieresis con su marca. Fondo opcional: con la CVar `debug.draw.TextBackground` (0 a 1; 0 por defecto, sin fondo) cada texto lleva detras un rectangulo negro con esa opacidad.
- **`Debug::draw*` desde C++** no envia nada en un juego sin `debug.draw.InGame` (pregunta `Debug.drawEnabled` como mucho cada 30 frames).
- **Pruebas (`cramion/Test.h`)**: el tiempo maximo de cada prueba va en tiempo real (una prueba que deja `Time.timeScale` a 0 tambien se corta); `Test::waitSeconds` y el limite de `Test::waitUntil` siguen con el tiempo del juego.
- Manual: pagina nueva *Corrutinas, tiempo y orden* y secciones nuevas en *Visual Scripting* (esperas y orden), *Blueprints*, *Ciclo de vida* y *Pruebas*.
- Pruebas: `CramionCoroutineTests` (nueva: planificador sin motor), `CramionApiDebugApiTests` (dibujo y letra de trazos) y `CramionCppScriptTests` (corrutinas, invoke, `Debug::draw*` y orden con un script compilado de verdad) y `CramionApiVisualScriptRuntimeTests` (esperas y orden de los grafos).

### Visual Scripting y Blueprints
- **Estado por llamada en las macros** (como Unreal): Do Once, Gate, Do N, Flip Flop, MultiGate, los Break de los
  bucles y el Retriggerable Delay de dentro de una macro guardan su estado **por cada llamada**
  (por la cadena de llamadas a macro en marcha), no uno por objeto. Dos llamadas a una macro con un Do Once disparan
  una vez cada una; un Gate cuyo *Start Closed* es una entrada de la macro empieza como diga esa entrada en cada
  llamada. Recompilar el grafo olvida el estado de los nodos y llamadas que cambiaron. CVar
  **`script.vs.MacroStatePerCall`** (1, guardada): 0 = uno por objeto, como antes de la 3.0.
- **Renombrar o mover un Blueprint** reescribe tambien el historial de deshacer y rehacer de **todas las pestanas de
  escena** (y el mundo congelado al dar Play): deshacer despues de renombrar ya no vuelve a la ruta vieja del
  `.crgraph` (que ya no existe) y el cambio de ruta no es un paso que se pueda deshacer.

### Audio: buses, mezclador con efectos y medidores
- **Buses como el AudioMixer de Unity / los Submix de Unreal** (`audio/Audio.h`, `Audio.cpp`): siempre existen `Master` y, colgando de el, `Musica`, `Efectos`, `Ambiente`, `Voces` y `UI`; el juego anade los suyos (`addBus(nombre, padre)` o simplemente escribiendo un nombre nuevo en `AudioSource::bus`, que se crea bajo Master). Cada bus tiene volumen (lineal 0..4 o en dB), silencio y padre; lo que llega a un bus es el producto de su volumen, el de sus padres, el silencio y el ducking. Los nombres no distinguen mayusculas y aceptan los de Unity/Unreal en ingles (`Music`, `SFX`, `Ambient`, `Voice`...).
- **`AudioSource.bus`** (Inspector: *Bus*; vacio = *Efectos*). Los sonidos sueltos (`playOneShot`) van por Efectos o por el bus que se pase (`Audio.playOneShot(..., bus)`; las lineas de dialogo van por Voces); **la lluvia, el viento y los truenos del clima van por Ambiente**. Una voz con su bus callado deja de ocupar una voz real (se virtualiza y vuelve donde tocaria).
- **Ducking** (sidechain): `addDucking("Voces", "Musica", -12, ataque, liberacion, umbral)`: mientras suena algo por un bus (o sus hijos), el otro baja esos dB con ataque y liberacion lineales en dB. Un bus no puede bajar a su padre ni a su hijo (se rechaza: oscilaria).
- **Instantaneas** (Snapshots): `setSnapshot("Pausa", {Musica = 0.3, Efectos = 0})`, `saveSnapshot("Normal")` y `transitionToSnapshot(nombre, segundos)` (fundido en dB).
- Los cambios de los buses duran lo que el `AudioSystem` (no los toca `stop()`: son las opciones del juego y sobreviven a los cambios de escena); `resetBuses()` lo deja como al empezar. El editor los restablece al parar Play (un juego que callaba Master ya no deja mudo al editor).
- API de scripts: `Audio.setVolume/getVolume` (el bus Master), `Audio.setBusVolume/getBusVolume`, `setBusVolumeDb/getBusVolumeDb`, `setBusMute/isBusMuted`, `getBusGain`, `getBuses`, `addBus`, `setBusParent`, `resetBuses`, `addDucking/removeDucking`, `setSnapshot/saveSnapshot/transitionToSnapshot/getSnapshots`. En C++: `AudioSystem::setBusVolume`... y el SDK (`Api.gen.h`, `Audio::setBusVolume(...)`).
- **Mezclador del proyecto en `ProjectSettings/AudioMixer.json`** (`AudioMixerSettings`, `audio::loadAudioMixerSettings` / `saveAudioMixerSettings`, `AudioSystem::applyMixerSettings` / `mixerSettings`): buses con padre, volumen, silencio, efectos y envios; ducking; instantaneas y la de inicio (`start_snapshot`). Lo que falte en el archivo va por defecto (se puede escribir a mano); un padre que no existe deja el bus bajo Master (aviso en la consola). Lo cargan el editor al abrir el proyecto y **el juego exportado** (CramionPlayer; la carpeta ProjectSettings ya se empaqueta entera). Sin el archivo, todo como antes. `resetBuses()` vuelve al mezclador del proyecto (o a los de serie si no hay).
- **Ventana > Mezclador de audio** en el editor (`EditorAudioMixer.cpp`): una tira por bus con **vumetro** (RMS, pico y pico retenido; marca de 0 dBFS), **fader en dB** (doble clic = 0 dB), **M** (silencio, se guarda) y **S** (solo, no se guarda); anadir y borrar buses (los de serie no; sus hijos pasan a su padre), cambiar el padre (el combo no ofrece los que cuelgan de el), efectos y envios del bus elegido, **ducking** editable (avisa si es entre padre e hijo, que no se aplica) e **instantaneas** editables (nueva con los faders de ahora, que buses toca y a cuanto, *Probar* con fundido, *Usar al empezar*, borrar). Se guarda al soltar el deslizador (no a cada paso del arrastre). En Play, tocar un bus cambia solo ese bus (lo que el juego hizo con los demas se queda); lo de estructura vuelve a aplicar el mezclador entero. El Play empieza con el mezclador (y su instantanea de inicio) como el juego exportado, y al parar vuelve a el.
- **Cada bus es un nodo del grafo de miniaudio** (`BusNode`): suma lo que le llega (voces, buses hijos y envios), pasa por sus efectos y su fader (volumen, silencio y ducking, fundido por bloque) y sale a su padre; Master sale al MasterFx de siempre. La reverberacion de las Audio Reverb Zone entra en Master y el clima en Ambiente. **Con todo a 1 y sin efectos se oye igual que antes** (comprobado en `CramionScriptingTests`). Si miniaudio no pudiera crear el nodo de un bus, sus voces van directas al MasterFx con el volumen de los buses en la voz.
- **Efectos por bus** (`AudioBusEffects`, todo apagado por defecto), en este orden: paso alto, paso bajo, **compresor** (umbral, relacion, ataque, liberacion, ganancia despues), **reverberacion** insertada (la Freeverb de las zonas; tamano, amortiguacion, mojado y seco), fader y **limitador** (techo en dB, detras del fader: lo que sale del bus nunca pasa de ahi). La memoria de la reverberacion se reserva en el hilo principal, nunca en el de audio.
- **Envios entre buses** (`addBusSend(de, a, nivel, antesDelFader)`, hasta 4 por bus, uno por destino): antes o despues del fader; sin ciclos por padres ni por envios (`setBusParent` tambien los mira). Un bus a 0 o callado con un envio antes del fader sigue mandando por el (sus sonidos no se virtualizan mientras lleguen a los altavoces por algun camino).
- **Solo** (`setBusSolo`): con algun bus en solo solo se oye lo que va por los buses en solo y sus hijos (sus padres lo dejan pasar); lo que les llega por un envio desde un bus que no esta en solo, no. Las voces que quedan fuera se virtualizan como las de un bus callado.
- **Medidores** (`busMeter`: pico, RMS y pico retenido que cae ~20 dB/s, de lo que sale de cada bus) para vumetros del juego o para reaccionar a la musica.
- **Repeticiones**: los sonidos sueltos guardan su bus (`ReplayEvent::bus`, solo si no es Efectos: las repeticiones viejas se leen igual) y suenan por el mismo bus al reproducirlas, en el juego y en el editor. `audio::setOneShotBusListener` (con el bus) sustituye a `setOneShotListener`, que sigue funcionando.
- `setBusParent` rechaza dejar un ducking entre un bus y uno de sus padres (como `addDucking`).
- Un valor NaN (por ejemplo un 0/0 en un script) en los efectos de un bus, un ducking o una instantanea ya no deja el juego sin sonido: vuelve al valor por defecto (en una instantanea, ese bus no se toca).
- API de scripts nueva: `Audio.setBusSolo/isBusSoloed`, `Audio.setBusEffect(bus, "lowpass|highpass|compressor|reverb|limiter", activo, opciones)` (tambien en castellano: `pasobajo`, `compresor`, `limitador`...), `getBusEffects`, `addBusSend/removeBusSend/getBusSends`, `getBusMeter` (`{peak, rms, peakHold, peakDb, rmsDb}`) y `getDucking`. En C++: `AudioSystem::setBusEffects`, `addBusSend`, `busMeter`... y el SDK (`Api.gen.h`, `Audio::setBusEffect(...)`).

### Consultas de física 3D
- **`boxCast`, `capsuleCast`, `sphereCastAll`, `boxCastAll`, `capsuleCastAll`, `overlapCapsule`** en `PhysicsSystem` (con `CastShape`/`CollideShape` de Jolt), con mascara de capas, `ignore` y triggers como `raycast`. La capsula va como en Unity (centros de sus dos semiesferas y radio). Los `*All` dan un impacto por cuerpo, del mas cercano al mas lejano.
- API de scripts: `Physics.boxCast`, `capsuleCast`, `raycastAll`, `sphereCastAll`, `boxCastAll`, `capsuleCastAll`, `overlapBox`, `overlapCapsule` (los argumentos de cola `mascara, ignorar, triggers` como en `raycast`). SDK de C++ a mano en `Script.h` (`Physics::boxCast(...)` con `RaycastHit*`, `Physics::raycastAll(...)` -> `std::vector<RaycastHit>`...).
- Los gizmos de consultas del editor las dibujan con los tipos de siempre (linea del recorrido y la forma donde acaba).

### Juntas de física (Jolt)
- **Componentes `FixedJoint`, `HingeJoint`, `SliderJoint`, `DistanceJoint`, `SpringJoint` y `ConfigurableJoint` (6DOF)** (`physics/Joints.h`, `src/physics/Joints.cpp`, `JointSet.h`), con las constraints de Jolt (`Fixed`, `Hinge`, `Slider`, `Distance`, `SixDOF`). Comun: cuerpo conectado (entidad con cuerpo; vacio = el mundo), anclaje y eje locales, anclaje conectado automatico o a mano, fuerza y par de rotura, y *Chocan entre si* (por defecto no, como Unity).
- **HingeJoint**: limites en grados, muelle hacia un angulo (rigidez/amortiguacion), motor (velocidad y par maximo) y friccion. **SliderJoint**: lo mismo en metros. **DistanceJoint**: distancia minima/maxima (-1 = la de partida) y muelle (Hz). **SpringJoint**: un DistanceJoint con muelle de 2 Hz por defecto. **ConfigurableJoint**: cada eje lineal y de giro Bloqueado/Limitado/Libre, limites, limites lineales blandos y empuje a posicion/giro.
- La pose de partida es la del primer paso simulado (al empezar el Play o al anadir la junta) y se guarda local a cada cuerpo: si la constraint se rehace (cuerpo recreado, cambio de limites de la 6DOF) los angulos y posiciones siguen contando desde ahi. Motor, muelle, limites de bisagra/corredera y distancias se cambian en marcha sin rehacerla (`setField` desde un script).
- **Rotura**: con `break_force`/`break_torque` > 0 se rompe si en un paso aguanta mas (con la fuerza de cada subpaso: con `collision_steps` > 1 ya no aguanta N veces mas); los scripts de la entidad reciben **`OnJointBreak` {joint, force, torque, connected}** y `PhysicsSystem::addJointBreakListener` avisa en C++. `PhysicsSystem::breakJoint`, `repairJoint`, `jointState` (activa, rota, fuerza, par, angulo, posicion), `jointDebug` y `activeJointCount`.
- API de scripts: `Physics.createJoint(entidad, "Hinge", conectado, {anchor = ..., axis = ..., use_limits = true, ...})`, `Physics.removeJoint`, `Physics.breakJoint`, `Physics.repairJoint`, `Physics.jointState`. Tambien con `addComponent("HingeJoint")` + `setField`.
- Inspector y escenas por la reflexion (registradas en *Fisica*); las escenas sin juntas se abren igual. Gizmo en el editor para lo seleccionado: punto de anclaje, linea al punto conectado y eje (rojo si esta rota).
- Con el origen flotante, las juntas ancladas al mundo mueven su punto con el desplazamiento (antes el cuerpo saltaba hacia el punto viejo).
- En modo edicion (fisica sin simular) no se crean juntas.
- **ConfigurableJoint**: **drives por eje** (*Por eje*: frecuencia, amortiguacion y fuerza/par maximo de cada eje lineal y de giro, como `xDrive`, `angularXDrive`... de Unity; frecuencia 0 = ese eje sin empuje), **empuje a velocidad** (`velocity_drive`, `target_velocity`, `target_angular_velocity`; manda sobre el empuje a posicion) y **limites de giro blandos** (`angular_limit_spring` Hz y `angular_limit_damping`). Jolt no tiene limites de giro blandos: el eje va libre y, antes de cada paso, si se pasa del limite, el motor de posicion de ese eje lo devuelve con ese muelle (mientras se esta pasando, el empuje a giro de ese eje no empuja). Los Hz son los de Jolt (con la inercia del cuerpo en su centro): un brazo largo cede mas de lo que dirian los Hz.
- **HingeJoint**: **giro libre** (`free_spin`, el `freeSpin` de Unity): el motor solo empuja hacia su sentido y nunca frena.
- **Iteraciones del solver por junta** (`solver_iterations`, 0 = las del proyecto) en todas: cadenas y ragdolls mas rigidos. Es lo que ofrece Jolt en lugar del `massScale`/`connectedMassScale` de Unity, que Jolt no tiene en sus constraints.
- **Red**: en los objetos de red (NetworkObject) manda el dueno: publica que juntas tiene rotas (variable de red `__joints`, un bit por tipo) y los demas las rompen o reparan igual, con su `OnJointBreak`. Si en otro equipo una junta se rompe sola (correcciones de la red con *Fisica local*), se vuelve a unir en el mismo frame sin `OnJointBreak`. CVar `net.ReplicateJoints` (1; 0 = cada equipo las suyas). Sin juntas en el mundo no cuesta nada.
- **Gizmo**: ademas del anclaje, la linea y el eje, el punto conectado, el arco de los limites de la bisagra (desde el lado conectado) con el angulo de ahora (circulo si no tiene limites), el recorrido de la corredera, la distancia minima y maxima de la cuerda o el muelle, y los arcos de giro y los tramos lineales de la ConfigurableJoint. **Editar anclaje** (boton en el Inspector de cada junta): asas en la vista para arrastrar el anclaje (azul) y, sin anclaje conectado automatico, el del otro lado (naranja); un paso de deshacer por arrastre.
- Las escenas y prefabs de antes cargan igual (los campos nuevos tienen su valor neutro: sin drives por eje, sin limites blandos, sin giro libre, 0 iteraciones).

### Animación de juego: capas, aditivas, root motion, eventos, curvas y montages
- **Capas en el Animator Controller** (como las de Unity): ademas de la maquina de siempre (la capa base), `layers` con su propia maquina de estados, **peso**, modo **Override** o **Aditiva**, **mascara de huesos** (lista de huesos con o sin hijos, o un asset reutilizable `.crmask`) y opcion de **sincronizarse** con otra capa (sigue su estado y su ciclo con otros clips). Las aditivas restan la pose de referencia: el primer fotograma de cada clip o un clip y un instante elegidos. Las capas mezclan con fundido cruzado (la inercializacion sigue siendo de la base). Un controlador sin capas se guarda y funciona exactamente igual que antes (version 1 del `.cranimator`; con capas, version 2 con la clave `layers`).
- **Root motion** por Animator (`root_motion`: *Apagado* por defecto, *Transform*, *Character Controller*, *Rigidbody* o *Script*; `root_bone`, vacio = el hueso mas alto del esqueleto). Se saca de la raiz el avance en XZ y el giro en Y (relativos al primer fotograma de cada clip, con la escala y el giro del nodo padre, p. ej. el `Armature` 0.01 de un FBX) y el personaje anima en el sitio. Funciona con Blend Trees, fundidos, capas y montages (un montage de cuerpo entero manda en el movimiento segun su peso); en bucle cuenta las vueltas y hacia atras con velocidad negativa. En Play mueve el Transform, llama a `move()` del Character Controller o pone la velocidad del Rigidbody (la entidad o el padre mas cercano que lo tenga). En modo *Script* llega `OnAnimatorMove(deltaPosicion, deltaGiroGrados)` y lo aplica el script, como en Unity.
- **Eventos (notifies), curvas y secciones en los clips**. Se guardan junto al clip sin tocar el `.crdata`: en la cabecera del `.cranim` (clave `meta` con su `version`; los motores de antes la ignoran) o, para los clips de dentro de un modelo, en `<modelo>.crdata.crclipmeta`. Los eventos llegan a los scripts como el mensaje `OnAnimationEvent {name, clip, params, time, layer}` (`Script::onAnimationEvent(nombre, clip, params)`; `params` es texto o JSON) **una sola vez** aunque el frame salte varias vueltas; al entrar en un estado suenan los del primer instante; en un Blend Tree solo los del clip que mas pesa y en un fundido solo los del estado que entra. Tambien con **Motion Matching** (capa -2). Las curvas float se leen con `entity().animatorCurve("nombre")` (media por pesos de lo que suena).
- **Montages** (`entity().playMontage("Golpe", {slot, blendIn, blendOut, speed, section})`): un clip puntual sobre el grafo, en el cuerpo entero o en el slot de una capa (usa su mascara), con fundido de entrada y salida, **secciones** (con salto a otra o bucle) y eventos; al acabar vuelve solo al grafo. `stopMontage`, `montageJumpToSection`, `isMontagePlaying`, `montageTime`, `montageSection`. Tambien sin Animator Controller.
- **Capas en la ventana Animator**: selector de capa (Base o las de encima, + y x) con su panel (nombre, peso, Override/Aditiva, clip de referencia, sincronizar con otra capa y huesos de la mascara); el grafo edita los estados y transiciones de la capa elegida.
- **Ventana de clips** (Ventana > *Clips de animacion (eventos)*): elige un clip del objeto animado seleccionado, lo reproduce o recorre con la linea de tiempo sobre el propio modelo en la Escena (vista previa: `AnimatorRuntime::preview_clip`), marca eventos (doble clic), los arrastra (al fotograma, con FPS), edita nombre, parametros y tiempo, anade secciones y guarda en el `.cranim` o en el archivo lateral del modelo.
- Un clip sin bucle parado al final ya no repite su ultimo evento ni sigue moviendo con root motion; `setLayerWeight` y `crossFadeLayer` por nombre en `start()` se guardan hasta que el controlador tiene sus capas.
- API de scripts nueva (Entity): `setLayerWeight`, `layerWeight`, `layerState`, `crossFadeLayer`, `playMontage`, `stopMontage`, `montageJumpToSection`, `isMontagePlaying`, `montageTime`, `montageSection`, `animatorCurve`, `rootMotionDelta`, `setRootMotion`. Mensajes `OnAnimationEvent` y `OnAnimatorMove`.
- **Ventana Animator**: el estado en vivo se resalta en **todas las capas** (el que suena en ambar con su progreso, el que se va en un fundido en ambar oscuro y el peso de la capa en el ultimo frame; `animatorLiveState`). *Saltar a este estado* salta en la capa elegida y no se ofrece en una capa sincronizada (`jumpAnimatorState`).
- **Selector de `.crmask`** en el panel de la capa (lista de las mascaras del proyecto o arrastrar una desde el Proyecto), *Guardar como .crmask* (los huesos de la lista pasan a un asset nuevo que la capa usa; `createBoneMaskAsset`, sin pisar uno que exista) y edicion de los huesos del `.crmask` elegido con *Guardar .crmask* (las capas que lo usan lo releen al momento). Tambien se crea desde el Proyecto: *+ Anadir* / *Crear* → *Mascara de huesos (.crmask)* (empieza con `Spine` y sus hijos).
- **Editor de curvas en la ventana de clips**: crear, renombrar y quitar curvas; grafico con la curva, sus claves y el cabezal; doble clic anade una clave, arrastrar la mueve en tiempo y valor (al fotograma con FPS; al pasar por encima de otra clave solo cambia el valor y la otra no se pierde), campos de tiempo y valor y *Quitar clave* (Supr). Se guardan como antes (cabecera del `.cranim` o `<modelo>.crdata.crclipmeta`).
- **Recarga en caliente** de los `.crmask` (las capas los releen, `RenderSync::reloadBoneMasks`, y el editor de huesos de la ventana Animator tambien si no tenia cambios sin guardar; un `.crmask` borrado deja a sus capas con su lista de huesos) y de los `<modelo>.crdata.crclipmeta` cambiados o borrados fuera del editor: se releen y lo que ya no esta en el archivo se quita del clip (los clips que vienen de un `.cranim` no se tocan; `applyModelClipMeta`). Al reimportar un modelo, los eventos y curvas de su archivo lateral se vuelven a poner.
- **DataPacks**: un modelo `.crdata` se lleva su `<modelo>.crdata.crclipmeta` y los `.cranimator` se miran por dentro. La exportacion del juego ya llevaba Assets entero.
- **Root motion con el Animator en pausa**: arrastrar el tiempo pone la pose en el sitio y sin movimiento.
- **LOD de animacion + root motion en modo Rigidbody**: en los frames que el LOD salta el cuerpo mantiene su velocidad y el siguiente reparte el acumulado entre los segundos de animacion que cubre (`AnimatorRuntime::root_delta_seconds`, `root_lod_hold`, `consumeRootMotion`): sin tirones lejos de la camara. Con Escena y Juego a la vez (dos pasadas por frame) la velocidad tambien sale bien.
- **Root motion y Motion Matching** en la misma entidad: el MM manda (lleva su propio `strip_root_motion`) y el nodo raiz del Animator no se aplica a su pose.
- **Manual**: pagina nueva *Animacion de juego* (capas y mascaras, root motion, eventos, curvas y secciones, montages) y apartados nuevos en *Prefabs* (cambios sueltos, anidados, variantes, pestana del prefab), *Ventanas de herramientas* (Animator) y *MCP*.

### Formas de mezcla (morph targets)
- **Se importan** de FBX (ufbx: canales de BlendShape con sus deltas de posición y normal; assimp: `aiMesh::mAnimMeshes`, también glTF) y **se guardan** en el modelo (`ModelData::blend_shapes`: nombre, peso por defecto, vértices y deltas dispersos; las de varias mallas con el mismo nombre son una) y en el `.crdata` y la caché, en un **bloque `BSHP` versionado** al final de la pieza (detrás del color de vértice): los lectores viejos lo ignoran, una versión futura del bloque se salta entera y un bloque dañado deja el modelo sin formas. Sin formas, los bytes son los de siempre.
- **Pesos animados por toma**: las curvas `DeformPercent` del FBX (ufbx) y las de morph de glTF (assimp) van en `AnimationClip::blend_tracks`.
- `applyBlendShapes` (referencia en la CPU), `sampleBlendShapeTrack`, `findBlendShape`; `scaleModel` escala las deltas. CVar **`asset.import.BlendShapes`** (activa).
- Un bloque `BSHP` con un tamano o una cuenta danados ya no impide cargar el modelo ni reserva gigas antes de fallar. Pruebas: `CramionFbxTests` (paridad y `testGltfMorph`, el camino de assimp) y `CramionMeshTests`.
- **Se ven en la GPU**: un compute nuevo, **`morph.comp`**, deforma los vertices de reposo de cada actor con algun peso distinto de 0 (64 hilos por grupo, un hilo por vertice; las formas empaquetadas por vertice con `asset::packBlendShapes`) y los escribe en una region propia de un buffer de vertices por hueco de frame, antes de las sombras, de la geometria y de `rt_skin.comp`. La piel se aplica encima (`skinned.vert`). Los dibujos de esos actores (G-buffer, sombras de cascada y locales, vidrio, contornos, picking y sus LODs, que comparten vertices) enlazan su region. **Sin formas, o con todos los pesos a 0, no hay instancia ni buffer: coste cero**, el actor se dibuja como siempre (y los rigidos siguen en los lotes instanciados).
- **Vectores de movimiento**: la posicion con los pesos del frame anterior va a una region reservada del buffer de huesos; `skinned.vert` y `surface.vert` la leen con `GpuSkinnedPush::kFlagMorphMotion` (bit 16) desde `gl_InstanceIndex` (el `firstInstance` del dibujo). TAA, DLSS, FSR y el desenfoque de movimiento no dejan estela en una cara que habla. Cuando los pesos vuelven a 0 se deforma un frame mas (con 0) para que la vuelta tambien llegue a los vectores.
- **Trazado de rayos**: la escena de rayos parte de los vertices deformados (`RayTracing::setMorphSource`; los personajes con formas activas, tambien los rigidos, pasan por `rt_skin.comp`).
- **Sondas de reflexion**: su captura (con su propio hueco de frame) deforma los suyos sin pisar los del frame de pantalla: todo el estado del morph va por hueco.
- **Modo compatible** (moviles con Vulkan 1.0), o si `morph.comp` no se pudo crear: la misma cuenta en la CPU (`asset::applyPackedBlendShapes`) sobre un buffer visible desde la CPU; sin vectores de movimiento de las formas.
- La esfera de cada actor crece con lo que sus formas sacan de la malla (`SkinnedModel::morphReach`, por el peso mayor y la escala) y un rigido que pasa a deformarse o vuelve al reposo invalida la cache de sombras estaticas.
- CVar **`render.BlendShapes`** (activa, guardada): con false, la malla base como antes.
- **Pesos por entidad** (como `SetBlendShapeWeight` de Unity): `MeshRenderer.blend_shapes`, lista de `{name, weight}` con las formas tocadas (las demas, el peso del modelo). Vacia no se escribe en la escena ni en el prefab: las escenas y prefabs de siempre quedan igual byte a byte.
- **Inspector**: *Formas de mezcla (N)* bajo el Mesh Renderer, un deslizador por forma (gris = el peso del modelo; **x** vuelve a el). Con deshacer.
- **API de scripts** (Entity): `setBlendShapeWeight(forma, peso)`, `getBlendShapeWeight(forma)`, `blendShapeCount()`, `blendShapeName(i)`; la forma por nombre o por indice. En una entidad sin MeshRenderer (la raiz de un personaje importado) usan el del primer descendiente cuyo modelo tiene formas. SDK de C++ regenerado con `cramion_sdkgen`.
- **Quien manda**: la pista de la animacion que mueve la forma, luego el peso del objeto (script o Inspector), luego el del modelo.
- **El Animator muestrea las pistas de peso** de los clips (`AnimationClip::blend_tracks`) como la pose: el clip, los fundidos y Blend Trees (una muestra sin pista aporta el peso por defecto), las capas *Override* (con su peso; la mascara de huesos no se aplica a las formas) y *Additive* (la diferencia con la referencia o el primer fotograma), y las **transiciones inerciales**: el peso sale del que se veia y se apaga con el mismo muelle que los huesos (`Inertializer::startShapes` / `applyShapes`), sin saltos. `Animator::blendShapeWeights()` / `blendShapeAnimated()`; `LocalPose::shapes`.
- **`.cranim` con pistas de peso**, por nombre de forma (sirven en otro modelo con las mismas formas): clave `"blend"` solo si el clip las tiene (los `.cranim` de siempre no cambian; los motores de antes la ignoran), tambien con el retargeting humanoide. Extraer clips (menu y MCP `extract_clips`) las conserva. Los clips externos del Animator, que se leen en otro hilo, llevan ya los nombres de las formas, y un clip solo de pesos (una toma de la cara, sin huesos) sirve.
- **Peso por defecto de las formas de FBX con assimp**: 0 (la cara neutra) en lugar del 1 que da assimp a los canales de un solo destino, con el que todas las formas se verian enteras.
- El *static batching* del exportador deja fuera las piezas con formas de mezcla (se deforman, como las que tienen esqueleto), y los vertices que la UV2 de lightmap duplica en las costuras llevan las formas de su original (la malla ya no se abre al deformarla).
- **Formas intermedias de FBX** (*in-betweens*, con ufbx): `BlendShape::in_betweens` (peso del canal y deltas absolutas); el peso interpola por tramos entre la base, las intermedias y la forma (el ultimo tramo se extrapola, como el FBX SDK). Van en el `.crdata` como extension `IBTW` dentro del bloque `BSHP` (los lectores de antes la saltan; sin intermedias, los bytes de siempre). Con assimp cada intermedia llega como una forma suelta.
- **Mallas con formas sin esqueleto** (una cara suelta, un objeto con morphs): con la CVar **`asset.import.BlendShapeMeshes`** (apagada, guardada) se importan como pieza animada y conservan sus formas y pistas (los dos cargadores). Apagada por defecto porque cambia las piezas de esos modelos al reimportarlos (las escenas apuntan a sus piezas por indice).
- Manual: pagina nueva *Formas de mezcla (morph targets)* (Guias de scripting).
- Pruebas: `CramionMeshTests` (empaquetado = referencia de la CPU, intermedias, `IBTW`, Animator, inercializacion, UV2 de lightmap, escena, API tambien desde la raiz, `.cranim`) y `CramionFbxTests` (mallas sin esqueleto e intermedias con ufbx y assimp, peso por defecto de FBX con assimp).

### Cargador de FBX con ufbx (detrás de una CVar)
- **ufbx 0.23.1 como cargador de FBX** (`CramionFX/vendor/ufbx`, MIT, un solo `.c`; `UfbxLoader.cpp`), como hizo Godot 4.3. Se elige con la CVar **`asset.fbx.Loader`** (`anterior` | `ufbx`, guardada en `ProjectSettings/CVars.json`). **Por defecto sigue el anterior (assimp)**: la paridad no sale igual en todos los FBX (ver abajo). Con `ufbx` lo usan la importación de assets (pieza animada y partida en piezas, LODs `_LOD0..` por nombre), la reimportación, `loadModel` (con su caché aparte, `.ufbx.cramcache`), `fileUnitScale` (Convert Units), `sourceIsAnimated` y las tomas sueltas de `loadAnimationClips` (retargeting de LocomotionPack). glTF y DAE siguen con assimp; OBJ con el lector propio.
- Da las mismas estructuras que el camino de assimp: jerarquía con la transformación local completa (pivotes incluidos) y la raíz con los ejes del archivo como `correctRootTransform` de assimp, una submalla por material, triángulos de cualquier polígono, vértices fusionados, UV con `v = 1 - v`, tangentes del archivo o calculadas, color de vértice, esqueleto (un hueso por nombre y matriz de enlace) con las 4 influencias de más peso, materiales (las mismas propiedades de FBX que assimp: difuso por su factor, `ShininessExponent` → rugosidad, `Maya|*`, `3dsMax|*`, convenio ORCA `_Specular`, `Bump` como normal map si lo es, opacidad) y texturas incrustadas o en archivo, tomas con las claves desde el inicio de la toma (LocalStart), y el escenario horneado (`force_static`).
- **Mejor que assimp**: lee FBX 6.1 (2006-2010) y archivos que assimp rechaza (274 de 714 del corpus de ufbx), triangula bien los n-gonos cóncavos, respeta la interpolación de las curvas (escalón, Bézier; assimp interpola lineal entre claves), hornea las transformaciones geométricas (pivotes de 3ds Max) en los vértices y compensa la escala sin herencia de Maya. Una toma rota no tumba el archivo: las pistas con valores no finitos se quitan con aviso (lo que hacía `repairAnimations`).
- **Pruebas de paridad**: `CramionFbxTests <carpetas>` (o `CRAMION_FBX_PARITY_DIRS`) carga cada FBX con los dos cargadores y compara triángulos, vértices, materiales, huesos, nodos y su pose en reposo, la piel en reposo, tomas, duraciones y la pose global de los nodos en 5 tiempos, con tolerancia relativa al tamaño del modelo. `--volcar archivo.fbx` enseña lo que sale de cada uno.

### Capas de render, arma en primera persona y contornos de juego
- **Capas de render** (como las Rendering Layers / culling mask de Unity y el `cull_mask` de Godot): `MeshRenderer.render_layers`
  (mascara de 32 bits, por defecto la capa 0) con los nombres de las capas del proyecto (las mismas 32 de
  *Proyecto > Capas* / `Physics.json`, como en Unity). `Camera.culling_mask` (por defecto todas) decide que capas dibuja
  cada camara: la vista principal, las Render Textures y, con ellas, las sondas de reflexion (la captura reutiliza lo que
  ve la camara principal, sin el viewmodel). Lo que una camara no ve sigue proyectando su sombra (como "Solo sombras").
- **Sombras por capas**: `Light.shadow_layers` (por defecto todas) en el sol, las puntuales y los focos: cada luz solo
  dibuja en su mapa la sombra de los actores de esas capas. Cambiar las capas de una luz local rehace su mapa en cache.
- **Arma en primera persona (viewmodel)**: modo de la `Camera` (`viewmodel_layers`, `viewmodel_fov`, `viewmodel_near`,
  `viewmodel_depth`). Los actores de esas capas se dibujan con su propio campo de vision y comprimidos en
  `[0, viewmodel_depth]` del rango de profundidad (el `glDepthRange` del arma de Quake, el First Person Rendering de UE5):
  no atraviesan paredes, van al G-buffer como los demas (luz normal, sombras recibidas en su sitio junto a la camara) y sus
  vectores de movimiento son los de su transform real del frame anterior (TAA/FSR 3/DLSS sin estela). No estan en la
  escena de rayos ni en las sondas y solo proyectan sombra con *El arma proyecta sombra* (ver abajo). Tambien en modo
  compatible (van por el camino de CPU). En VR, con *Arma tambien en VR*; en camaras ortograficas no se aplica.
- **Contornos de juego**: componente **Outline** (*Renderizado > Contorno*): color, opacidad, grosor en pixeles, *Siempre /
  Solo tapado / Solo visible*, relleno de la parte tapada (silueta a traves de paredes de un MOBA), pulso (Hz y minimo) e
  *Incluir hijos* (personajes por piezas). Funciona en el juego exportado y en la vista Juego (no es el contorno de
  seleccion del editor): mascara propia con la silueta entera y la parte visible (como el Custom Depth/Stencil de UE5) y
  composicion sobre la imagen final (`game_outline.frag`, hasta 15 estilos distintos a la vez). Se dibuja tambien en las
  Render Textures; no en las capturas de sondas ni en Wireframe.
- **DLSS con mascara reactiva**: la misma mascara que ya recibian FSR 3 y el TAA propio (transparentes, particulas,
  reflejos nitidos) llega a NGX como *Bias Current Color Mask* (`pInBiasCurrentColorMask`; `pInTransparencyMask` sigue
  reservada en el SDK 310.9). CVar `render.DlssReactiveMask` (1 por defecto).
- Los Mesh Renderer con capas distintas de la 0, o con contorno (Outline propio o de un padre con *Incluir hijos*), no entran en el lote estatico del juego exportado.
- Las escenas de antes cargan igual (sin los campos nuevos: capa 0, culling mask y sombras "todas", sin viewmodel).
  Pruebas: `CramionRenderLayersTests`.
- **Capas de render en todo lo que se dibuja**: ademas del Mesh Renderer, *Capas de render* (`render_layers`, por
  defecto la capa 0) en **Particle System**, **Visual Effect** (VFX Graph, con sus subemisores), **Terreno** y
  **Terreno grande (teselas)** (con su hierba), **Vegetacion** (una para todo el bosque instanciado: la del bosque que
  manda), **Mundo de bloques** (con su agua), **Agua**, **Sprite Renderer**, **Tilemap** y **Decal** (el fuego, los
  fluidos, la lluvia y la nieve y la interfaz en el mundo siguen sin capas). La *Culling Mask* de cada camara (vista
  principal, Render Textures, cada ojo de VR) decide que se dibuja; lo que no ve sigue haciendo sombra. Las *Capas
  con sombra* de cada luz (sol, puntuales y focos) quitan tambien la sombra del terreno, los bloques y la vegetacion.
  Cambiar en marcha las capas de un Mesh Renderer, de un terreno o de los bloques vuelve a dibujar las sombras
  guardadas (cascadas del sol y mapas en cache de las luces locales).
- **Sondas de reflexion con capas propias**: la **Reflection Probe** colocada tiene su *Culling Mask* (todas por
  defecto, como en Unity) con la que se hornea; la sonda que sigue a la camara usa la de la camara salvo que la
  Camara active *Capas propias de la sonda* (y elija cuales). Con capas distintas de las de la camara, el escenario
  de esa captura se dibuja por la CPU (los lotes de la GPU estan hechos con la de la camara): mas caro, solo si se
  pide. Cambiar esas capas (o las de un terreno, los bloques o la vegetacion) recaptura la sonda.
- **Arma en primera persona completa**: *El arma proyecta sombra* (desde donde esta de verdad, en el sol y las luces
  locales; sin ella, como antes, no proyecta), *Arma tambien en VR* (con el casco: sin tocar el campo de vision, solo
  delante de todo, igual en los dos ojos) y el **Outline** del propio arma (con su profundidad comprimida). Lo
  transparente del arma (el cristal de la mira) va delante de las paredes cercanas.
- **Sombras por rayos por capas**: las sombras por trazado de rayos respetan *Capas con sombra* (sol y luces locales)
  con tres bits libres de la mascara de instancia de la TLAS (la TLAS solo tiene 8 bits). Los
  bloques (que van por su rejilla de ocupacion, no por la TLAS) tambien.
- **Editor**: boton *Capas* en la cabecera de la vista Escena (vista previa de la culling mask: *Todas*, *Culling Mask
  de la camara principal* o *Elegidas a mano*; solo la vista Escena, no se guarda). Las **luces de una Data Layer con
  "Visible en el editor" apagado ya no iluminan** la vista Escena (antes se ocultaba su malla y su luz seguia; un sol
  oculto deja el del cielo). En Play no se oculta nada, como antes.
- Manual: pagina nueva *Capas de render* (culling mask, sombras y sondas por capas, arma en primera persona,
  contornos de juego, vista previa del editor y scripts).
- Las escenas de antes cargan igual (sin los campos nuevos: capa 0, sondas "como la camara" / todas). Pruebas: las
  nuevas de `CramionRenderLayersTests`.

### Salida de imagen: baja latencia, HDR10/scRGB y LUT .cube
- **Baja latencia** (`GraphicsSettings::low_latency`: apagada / activada / activada + boost): con NVIDIA Reflex
  (`VK_NV_low_latency2`: `vkLatencySleepNV` antes de leer la entrada, marcas de simulacion, envio y presentacion,
  modo boost), AMD Anti-Lag 2 (`VK_AMD_anti_lag`: marca de entrada y de presentacion) o, con cualquier GPU que tenga
  `VK_KHR_present_id` + `VK_KHR_present_wait`, esperando a que se presente el frame anterior (boost) o el de antes
  (activada) en vez de acumular frames. Elige solo, en ese orden. Sin ninguna extension, igual que antes. El juego
  exportado espera al principio del bucle, antes de leer la entrada (`VulkanRenderer::beginLatencyFrame`); si nadie la
  llama, `drawFrame` lo hace al empezar. Esperas con tope de 100 ms.
- **Latencia en `[Rendimiento]`**: al final de la linea, `| latencia X ms (modo, metodo) | salida SDR/HDR10/scRGB`.
  Con Reflex, sus tiempos (de la entrada al final del render en la GPU); con present_wait, de empezar el frame a
  presentarse; sin ellos, estimada por las fences (`~X ms`, una cota).
- **Salida HDR10 (PQ, BT.2020) y scRGB** (`GraphicsSettings::hdr_output`: SDR / automatica / HDR10 / scRGB, con
  `hdr_paper_white` 80..500 nits y `hdr_max_nits` hasta 10000) cuando la pantalla y el driver la ofrecen
  (`VK_EXT_swapchain_colorspace`; metadatos con `VK_EXT_hdr_metadata`). Si no se puede, SDR (y lo dice el log).
  La escena terminada (composicion, FXAA, UI en el mundo) va al brillo de papel; la UI de pantalla (ImGui, la UI del
  juego) se dibuja aparte sobre transparente y se compone encima, siempre al brillo de papel; las luces de la
  escena suben por encima del papel con un mapa de ganancia (ver abajo),
  solo donde el SDR ya llega a su blanco (los medios tonos no cambian). `hdr_output.frag`.
- **LUT 3D importable (.cube)** en la gradacion de color del componente PostProcessing (`color_lut`, ruta relativa al
  proyecto, y `color_lut_intensity`): la de DaVinci Resolve, Photoshop o Lightroom, sobre la imagen ya con el tono en
  sRGB (`composite.frag`, binding 7, textura 3D RGBA16F). Lee `LUT_3D_SIZE` (2..256), `LUT_1D_SIZE` (se convierte
  a un cubo de 33), `DOMAIN_MIN/MAX`, `LUT_3D_INPUT_RANGE`, `TITLE`, comentarios, BOM y CRLF; los errores dicen la
  linea. Los volumenes la mezclan: la intensidad sube o baja desde 0 y entre dos LUT la primera baja a 0 hasta la mitad y la segunda sube desde 0 (sin saltos de color); volver a la misma LUT no relee el `.cube`.
- Todo apagado por defecto: con los valores de siempre el formato del swapchain, la presentacion y la composicion son los de antes. En Android se fuerzan apagados HDR y baja latencia. Pruebas: `CramionOutputTests`.
- **Salida HDR exacta por canal y con el tono de la escena**: el mapa de ganancia sale de una variante de la
  composicion (`composite.frag` con `CRAMION_HDR_GAIN`,
  `composite_hdr_gain.frag.spv`), que usa los mismos ajustes y el mismo tonemapper que eligio la escena (PBR Neutral, ACES,
  AgX, AgX Punchy o ninguno), con la exposicion, el bloom, los rayos, los destellos y la gradacion en HDR de ese
  frame, y escribe por canal lo que la pantalla HDR da de mas: el tono con el hombro llevado hasta los nits maximos
  (`pico * T(x / pico)`) entre el SDR, solo donde el SDR ya llega a su blanco (el peso, por el canal mas alto). La
  saturacion y la viveza de la escena se aplican con los mismos pesos al SDR y al HDR (un look en blanco y negro
  sigue en blanco y negro en las luces) y con el filtro de daltonismo la ganancia es comun (la de la luminancia). La
  salida multiplica por la ganancia (0..pico por canal) la imagen ya gradada: sin LUT ni vineta el resultado es el
  tono HDR exacto, y con ellas se conserva la gradacion. Mapa RGBA16F a la resolucion de la imagen final (tambien con
  la cadena corta de FSR 1).
- **La UI en el mundo, los planos de video, los contornos y los gizmos no se aclaran en HDR**: tras la composicion
  se copia la imagen de la escena; donde la imagen final ya no es esa (se dibujo algo encima), sin ganancia.
- **NVIDIA Reflex completo**: la cola de transferencia (subidas del streaming) se marca fuera de banda
  (`vkQueueNotifyOutOfBandNV`); marcas de simulacion y de envio completas tambien sin `beginLatencyFrame` (editor);
  **indicador de latencia** (marca TRIGGER_FLASH con el clic izquierdo en el juego) con el ajuste nuevo
  `latency_flash` (apagado por defecto; casilla en Ajustes de render > Salida); el tope de FPS del juego
  (`fps_limit`) lo aplica Reflex (`minimumIntervalUs`) o Anti-Lag 2 (`maxFPS`) antes de leer la entrada, y el bucle
  del juego ya no espera otra vez al final del frame; boost como antes. **Latencia del PC** con Reflex: de la entrada
  (o el inicio de la simulacion) a lo ultimo del frame (fin del render en la GPU o de la presentacion), y por partes
  (simulacion, envio, presentacion, driver, cola del sistema, GPU), al final de la linea `[Rendimiento]`
  (`| latencia del PC X ms (...)`, solo con Reflex) y en `Graphics.get("pc_latency_ms")`.
- **LUT .cube**: cache de 4 LUT subidas (cambiar de volumen no relee el disco ni espera a la GPU: el binding de cada
  hueco de frame se cambia cuando ese hueco ya no esta en vuelo); editar el `.cube` en disco lo recarga (se mira la
  fecha cada segundo; si el archivo nuevo no se puede leer se queda la LUT anterior, y una que fallo se reintenta
  cuando el archivo cambia). Inspector: el campo `LUT (.cube)` del PostProcessing tiene el buscador de archivos
  (los `.cube` de Assets; el panel Proyecto no los enseña, asi que no se arrastran desde ahi).
- **Manual**: pagina nueva "Salida de imagen: HDR, baja latencia y LUT" (Graficos) y las opciones de salida en la
  tabla de `Graphics` y la LUT en la del PostProcessing.

### Sondas de reflexión con caja (como las Reflection Probe de Unity)
- **Componente `ReflectionProbeBox`** (*Reflection Probe*, categoria Iluminacion; `CramionCore/lighting/ReflectionProbes.h`): caja de influencia centrada en el objeto (sin giro), `blend_distance` (metros hacia dentro en que entra fundiendose), `priority`, `intensity` y `box_projection` (paralaje de caja). Boton *+ Reflection Probe* en la ventana Iluminacion.
- **Horneado**: en el Inspector (*Hornear esta sonda* / *Hornear todas*) o por MCP (`bake_reflection_probes`, con `entity` opcional). Cada sonda se captura como la sonda de la camara (las seis caras con la escena completa: sombras, SSAO/GTAO, SSR, GI de pantalla, nubes, terreno y vegetacion), se prefiltra por rugosidad (`probe_prefilter.comp`, los mismos 6 niveles que el IBL) y se lee a la CPU. Se guarda en **`<escena>.crrefl`** junto a la escena (cubos RGBA16F con sus mips, con FNV por cubo) y lo cargan el editor y el juego al abrir la escena. Hornear una sola sonda conserva el horneado de las demas y quita el de las que ya no existen.
- **Sombreado** (`lighting.frag`): las 8 sondas horneadas mas cercanas a la camara van al final de `GpuLights` (ordenadas por prioridad y, a igual prioridad, por la caja mas pequena); cada pixel mezcla **2 sondas**: manda la primera de ese orden que le llega, con el peso de su fundido, y de las demas la que mas pesa rellena lo que deja la primera (una habitacion dentro de un edificio entra fundiendose en su borde) y lo que queda sin sonda colocada se queda con la **sonda de la camara** o el cielo, como antes. Con la proyeccion de caja el reflejo se lee hacia el punto de la pared de la caja que ve el rayo (interiores creibles). Donde las colocadas cubren del todo, la sonda de la camara ni se calcula.
- Array de cubos en el binding 31 de la iluminacion (hasta 64 cubos en memoria, ~1 MB cada uno). Sin `.crrefl` no cambia nada: las escenas de antes se ven igual y no se espera a la GPU al abrirlas.
- CVar **`render.probe.Placed`** (1): 0 = solo la sonda de la camara (como antes).
- **Modo compatible (Android, Vulkan 1.0)**: las sondas colocadas tambien se usan alli, **una por frame**: la que manda donde esta la camara (la primera que pesa algo en el orden de siempre: prioridad y luego la caja mas pequena) o, si la camara no esta en ninguna caja, la mas cercana (`pickSinglePlacedProbe`). Su cubo va en el hueco de la sonda de la camara (binding 18; en ese modo no hay sonda de la camara), porque la iluminacion compatible ya usa las 16 texturas del minimo de Vulkan y no hay `imageCubeArray`. Con su fundido y su proyeccion de caja, sin mezcla con otra sonda; fuera de su caja, el cielo como antes. Tambien en la iluminacion minima del movil (Baja) y en el vidrio y el agua (la misma sonda, en el binding 7 de su set). Cada horneado es un cubo suelto en la GPU (~1 MB); el descriptor del set del frame solo cambia cuando cambia la sonda (tras la espera de su fence). En el modo compatible no se hornea: se hace en el PC y el `.crrefl` va con el juego.
- **Vidrio y agua** (`glass.frag`, `water.frag`): sus reflejos de respaldo (lo que el SSR no encuentra) usan tambien las sondas colocadas, con la misma mezcla de 2 por pixel y la proyeccion de caja que la iluminacion (`placed_probes.glsl`, compartido con `lighting_body.glsl`). El mismo array de cubos en el binding 12 del set del vidrio. En el modo compatible, la unica sonda del frame, como la iluminacion: su cubo en el binding 7 del set del vidrio (el hueco de la sonda de la camara, que alli no existe).
- **Hornear con el trazado de rayos encendido**: se hornea por rasterizacion (el trazado se pausa solo durante el horneado, sin pasar por `setRayTracingEnabled`: ni el presupuesto ni las historias se tocan, y vuelve igual al terminar; la oclusion del cielo desde arriba no se usa en la captura).
- **`.crrefl` comprimido** (version 2): por cubo, codec y bytes guardados; codec 1 = la diferencia de cada half con el del mismo canal del texel anterior, en dos planos de bytes (bajos y altos) y zstd, sin perdida. En las pruebas (128 px, 6 mips, ~1 MB por cubo sin comprimir): 2 cubos de degradados suaves, el 0,5 % de lo que ocupaban (10 KB de 2 MB); uno con ruido de +-8 % por canal en el mip 0 (texturas), el 48,1 % (0,5 MB). Un cubo que comprimido no ocupa menos se guarda tal cual (codec 0). Se siguen leyendo los `.crrefl` v1 ya guardados y al volver a hornear salen en v2. Sin BC6H: no hay codificador en el motor, en el movil no hay BC y el cubo se sube una vez al abrir la escena (lo que se gana es disco y paquete, no VRAM).
- **Gizmo de la caja** en la vista Escena (la seleccionada siempre; las demas con el boton Gizmos, como los volumenes de post-proceso): la caja de influencia y, por dentro, donde acaba el fundido. Azul claro si esta horneada, **naranja si se movio desde el horneado** (mas de 5 cm; con una linea hasta donde se horneo), gris sin hornear.
- **API de scripts**: `Graphics.bakeReflectionProbes([entidad])` hornea en memoria (sin `.crrefl`; p. ej. al cambiar la hora del dia o al abrir una puerta; las sondas de las celdas descargadas del World Partition conservan su horneado) y devuelve cuantas horneo (-1 si no pudo: sin host, entidad sin Reflection Probe, argumento que no es entidad, modo compatible, ningun frame dibujado); `Graphics.reflectionProbes()` da cada sonda `{entity, active, position, size, priority, intensity, baked, stale, moved}`. Espera a la GPU (decenas de ms por sonda): para momentos puntuales. En el Play del editor, al salir vuelven las del `.crrefl`. En C++: `Graphics::bakeReflectionProbes(entidad)`, `Graphics::reflectionProbes()` (SDK regenerado).
- **MCP**: `reflection_probes` (nueva) consulta sin hornear: `supported`, `enabled`, `active_last_frame`, `file`, `stale`, `unbaked` y `probes[]` (con `active`, `baked`, `stale`, `moved_since_bake`); `bake_reflection_probes` devuelve lo mismo por sonda y funciona con el trazado de rayos encendido.
- Manual: pagina nueva *Sondas de reflexion* (grupo El editor) y el componente en la referencia de *Iluminacion*.
- Pruebas: `CramionReflectionProbeTests` (peso y fundido de la caja, proyeccion de caja, eleccion de las sondas del frame, mezcla de las 2 que mas pesan, empaquetado std140 de `GpuLights`, archivo `.crrefl` de ida y vuelta, danado/cortado/version futura, y el componente guardado y vuelto a leer con escenas de antes).

### GTAO (oclusión ambiental por horizontes)
- **`gtao.frag`** (XeGTAO de Intel, MIT; `THIRD_PARTY_NOTICES.md`): 2 cortes x 4 pasos a cada lado con el patron de 4x4 del SSAO (el mismo desenfoque de `lighting.frag` quita el ruido) y, con TAA/FSR 2+/DLSS, el patron cambia cada frame y la historia lo acumula. Escribe la visibilidad, la profundidad y la **normal doblada** (octaedro, mundo).
- En `lighting.frag`: la irradiancia del cielo se mira con la normal doblada y el respaldo del reflejo (sonda/cielo) lleva ademas **oclusion especular** de cono contra cono (GTSO, Jimenez 2016) con la normal doblada. Lo que encontro el SSR no se ocluye (como antes).
- CVar **`render.ao.Gtao`** (0 por defecto): GTAO en lugar del SSAO desde el nivel Medio; en Bajo y en el modo compatible (movil) sigue el SSAO de siempre. Con GI por rayos no se calcula ninguno de los dos (como antes). Misma imagen, mismos sets y mismo pase que el SSAO (sin pases ni palancas nuevos); push constant de 16 bytes.
- La imagen del SSAO pasa a RGBA16F desde el nivel Medio en PC (antes RG16F) para guardar la normal doblada; en gama baja y en el modo compatible sigue en RG16F (alli no hay GTAO).
- Con `render.ao.Gtao` (apagada por defecto) en el modo compatible va una **version ligera de `gtao.frag`**: 1 corte x 4 pasos a cada lado (8 lecturas de profundidad, la mitad que las 16 del SSAO) y sin normal doblada (la imagen alli es RG16F); la iluminacion la lee como el SSAO, con el mismo desenfoque de 4x4. A la resolucion del SSAO, no a media: con la mitad de lecturas de profundidad (su coste en GPU sin medir), y a media resolucion haria falta otra imagen y un pase nuevo para subirla sin borrar los bordes (el desenfoque de 4x4 de la iluminacion cuenta con el patron a resolucion completa). En gama baja de PC sigue el SSAO.

### Transparentes: niebla común, orden entre familias y OIT
- **Niebla en todo lo transparente** (`render.FogOnTransparents`, 0 por defecto = como antes): las particulas, los VFX, los sprites, el vidrio, los `.crshader` con `domain transparent` y el agua leen la misma niebla que lo opaco desde un set comun (`TransparentFog.h`, `transparent_fog_common.glsl`; el ultimo set del layout de cada pasada). `1` = la niebla de altura/distancia de `lighting.frag` (misma formula estable y mismo color: luz media del cielo por sus armonicos, halo hacia el sol y minimo nocturno); `2` = ademas la luz volumetrica hasta cada fragmento. Cada familia la mezcla segun su mezcla: lo que tapa (alfa, vidrio) recibe la luz de la niebla; lo aditivo solo se apaga. Las vistas sin luz del editor (Unlit, Wireframe, depuracion de lightmaps) no llevan niebla.
- **Luz volumetrica en froxels** (modo 2): `volumetric_froxels.comp` integra la MISMA luz que `volumetric.frag` (polvo, volumenes de niebla, sol con sus cascadas, cielo y luces locales) en un volumen de 160 x 90 columnas x 64 rebanadas exponenciales (0,25 a 250 m, RGBA16F, unos 7 MB que solo se reservan la primera vez que se pide). Comparte el codigo con `volumetric.frag` (`volumetric_common.glsl`; el SPIR-V de `volumetric.frag` sale identico) y copia cada frame los descriptores de su set. Solo con la luz volumetrica activa y camara en perspectiva; el **modo compatible** se queda en la niebla analitica (su set no tiene el volumen).
- **Orden entre familias** (`render.TransparentSort`, apagado): el vidrio, los sprites, las particulas y los VFX se dibujan en un solo renderizado y ordenados juntos de atras adelante (`TransparentOrder.h`): las piezas gruesas (cada submalla de vidrio, cada lote de sprites, cada efecto del VFX Graph) se mezclan por distancia sin cambiar su orden interno, y las particulas caen en su hueco entre ellas (busqueda binaria sobre los minimos acumulados, reparto estable). El humo detras de una ventana ya no se pinta encima del cristal. La clave es la distancia a la camara; con una camara ortografica, la profundidad a lo largo de la vista (en 2D todo lo del mismo plano empata). A igual clave, el orden de siempre. El vidrio con transmision recibe una copia nueva de la escena cuando hay algo dibujado entre dos tandas de vidrio (hasta 4 por vista). El agua y los liquidos van antes que todo (ahora el vidrio va detras del agua).
- **OIT opcional** (`render.Oit`, apagado; nunca en el modo compatible): weighted blended OIT (McGuire y Bavoil 2013) para las particulas de mezcla alfa y los VFX de mezcla alfa y premultiplicada (`OitPass.h`): se suman sin ordenar en un acumulado RGBA16F (rgb = suma de c a w, a = producto de 1 - a) y un peso R16F, los dos con la misma mezcla (no hace falta `independentBlend`), y `oit_composite.frag` los compone una vez sobre la imagen HDR (tambien su cobertura en la mascara reactiva). Los VFX opacos van antes y lo aditivo despues. Unos 10 bytes por pixel que se liberan al apagarlo. Con el orden comun tambien encendido, el vidrio y los sprites van ordenados y las particulas y los VFX por el OIT, despues.
- Pruebas: `CramionTransparentTests` (nueva: mezcla de piezas, huecos contra fuerza bruta, reparto estable, tandas de dibujo, rebanadas de los froxels, la mezcla del OIT en un pixel) y `CramionShaderTests` (cada transparente declara el set de la niebla donde lo enlaza su pasada, el volumen solo fuera del modo compatible, el OIT solo fuera del modo compatible). Manual: `docs-src/pages/transparentes.html`.

### Color de vértice, datos por instancia, voronoi y nombres de depuración en la GPU
- **Color de vertice de punta a punta** (como el `COLOR_0` de glTF; RGBA8, 4 bytes por vertice y solo en los modelos que lo traen: una malla sin color no ocupa mas ni dibuja mas lento):
  - **Importar**: FBX (assimp y ufbx) y glTF/GLB ya lo traian a `ModelData::vertex_colors`; ahora con pruebas. **OBJ, nuevo**: `v x y z r g b` y `v x y z r g b a` (MeshLab, Blender, Houdini), de 0 a 1 (lo que pasa de 1 se queda en 1) o, si todos los canales del archivo son enteros y alguno pasa de 1, el archivo entero de 0 a 255; y el *polypaint* de ZBrush (lineas `#MRGB`), que manda sobre el otro. En un OBJ con color, los vertices sin el quedan en blanco; `v x y z w` (un numero de mas) sigue sin color. Un OBJ sin color no lleva `vertex_colors` (sin coste). Las caches `.obj.cramcache` de antes (escenas de demo) se rehacen una vez; las de los demas formatos siguen valiendo.
  - **Mallas por codigo**: `Mesh.colors` (`colors()` / `setColors(lista)` en C++ y en el SDK): un `Vec3` (alfa 1) o `{r, g, b, a}` de 0 a 1 por vertice; lista vacia = sin color. `validate()` avisa si no hay tantos como vertices. Material de submalla: campo `vertexColor` en `setMaterial` / `getMaterial` (en vivo, sin volver a subir la malla).
  - **Por objeto**: `MeshRenderer.vertex_color` (Inspector: *Color de vertice*; `entity().setMaterialParam("vertexColor", true)`): el color de vertice multiplica el color base de todos sus materiales solo en ese objeto, sin otro `.crmat`. Va en el registro por instancia (bit 1 de `info.w` de `GpuLightmapRecord`): no rompe el instanciado. Lo aplican `skinned.frag`, `surface.frag` (tras `surface()`, como el tinte), `surface_forward.frag` y `glass.frag`. El static batching deja fuera a esos objetos, como a los que tienen tinte o datos propios.
  - **Material**: la casilla *Color de vertice* en el editor de materiales (el `.crmat` ya guardaba `vertex_color`, pero no se podia marcar); en vivo.
  - **Shaders propios**: `VERTEX_COLOR` tambien con `domain transparent` (`surface_forward.frag`) y en la sombra de `vertex()` (`surface_shadow.vert`): la sombra se mueve igual que el objeto aunque `vertex()` use el color. En el Shader Graph, el nodo *Color de vertice* de siempre.
  - **Vista de depuracion *Color de vertice*** (boton **LM** de la vista Escena; MCP `set_lighting_mode {"debug_view": "vertex_color"}`): el color tal cual, sin luz; magenta oscuro = el modelo no lo trae (terreno, follaje y voxeles tambien). Va por la tuberia de las vistas de los lightmaps (`SceneDrawMode::VertexColor`): sin coste fuera de ella.
- **`INSTANCE_DATA` tambien en `vertex()`** (y en su sombra): los dos `vec4` de `MeshRenderer.instance_data` (Inspector *Datos de instancia 0* / *1*, `setMaterialParam(0/1, ...)`), que antes valian cero en los vertices. `surface.vert` y `surface_shadow.vert` leen el registro del hueco de su instancia (con instanciado por GPU, el de cada instancia). Un `vertex()` que no los usa no lee nada mas (el compilador quita el buffer). En el modo compatible no hay `.crshader`: siguen en cero.
- **Nodo *Datos de instancia*** (Entrada) en el Shader Graph: *Dato 0* y *Dato 1*, en la superficie y en los vertices (en la vista previa, cero).
- **Una sola voronoi**: `voronoi(p, jitter)` (`vec2` y `vec3`) en los `.crshader`; `voronoi(p)` es `jitter` = 1 (la de siempre, mismo resultado). El nodo *Voronoi* del Shader Graph llama a esa funcion (antes tenia su propia copia con otro hash) y gana la salida *Bordes* (F2 - F1); su vista previa en la CPU replica el hash de la GPU. Un grafo ya guardado conserva su `.crshader`; al volver a guardarlo, las celdas cambian de sitio (otro hash).
- **Nombres en RenderDoc y Nsight**: con la validacion o con la variable de entorno **`CRAMION_VK_DEBUG_NAMES=1`** (nueva: `VK_EXT_debug_utils` sin la validacion ni su coste; si el driver no la tiene, se dice en la consola y todo sigue igual). Los pipelines sin nombre propio llevan el de sus shaders (`skinned.vert + skinned.frag`), los de los `.crshader` el de su archivo (`crshader Shaders/Agua.crshader (G-buffer)`, `(transparente)`, `(sombra)`, `(sombra local)`) y las texturas de los modelos `Modelo: textura`. Sin la extension ni se calculan.
- Pruebas: `CramionShaderTests` (color de vertice y datos por instancia en `surface()`, `vertex()` y su sombra, transparente, variante del modo compatible, nodos del grafo y voronoi en la CPU), `CramionMeshTests` (colores de `Mesh`, OBJ con color: escala por archivo, ZBrush y su cache; static batching), `CramionFbxTests` (FBX con assimp y ufbx, glTF), `CramionApiMeshApiTests` (`colors`, `vertexColor`) y `CramionApiEntityApiTests` (`setMaterialParam("vertexColor")`).

### Terreno: agujeros, capas triplanares y mezcla por altura
- **Agujeros** (entradas de cuevas, tuneles, minas; como los *Terrain Holes* de Unity): una mascara por vertice del mapa de alturas (`TerrainData::setHole/isHole/holeAt/clearHoles`, `kTerrainHole`). Un triangulo de la rejilla desaparece si cualquiera de sus tres vertices es agujero, con la misma diagonal que el `HeightFieldShape` de Jolt (`terrain::holeAtGrid`), asi que lo que se ve, lo que se pisa, la NavMesh y los rayos coinciden a cualquier LOD. Sin agujeros no hay mascara (ni memoria, ni imagen en la GPU, ni coste).
  - **Editor**: herramienta **Agujeros** del pincel del terreno (clic abre en todo el radio, `Mayus` tapa; sin fuerza ni caida), contador de vertices y **Quitar todos los agujeros**; cada trazo es un paso de deshacer (con la mascara). El pincel sigue viendo el suelo dentro de un agujero (para taparlo).
  - **Render**: `terrain.frag` descarta los pixeles de un agujero (y los faldones de los trozos que cuelgan en un agujero, por su borde) y la sombra del terreno con agujeros pasa por `terrain_shadow.frag` (la de siempre sigue sin fragment shader). La decision es por pixel con la mascara completa (R8, binding 6 del set del terreno, `terrain_holes.glsl`): sin grietas entre LODs en los bordes de un agujero. Variante de la pipeline por constante de especializacion (20, `kTerrainHoles`), creada la primera vez que un terreno la pide: los terrenos sin agujeros siguen en la pipeline de siempre (con su early-Z).
  - **Fisica**: con agujeros, el `HeightFieldShape` va en la rejilla exacta de las alturas con `cNoCollisionValue` en los vertices agujero (sin agujeros, el remuestreo de siempre). **Navegacion**: fuera las celdas que tocan un agujero (`gatherTerrainPiece`). **Hierba** de la GPU (`grass_cull.comp`) y **follaje** (`Foliage`): nada dentro. **Rayos del terreno** (`terrain::raycast`): lo atraviesan; con agujeros el terreno es una lamina (se toca tambien por debajo, desde una cueva); `ignore_holes` para el pincel.
  - **`.crterrain` version 2**: solo cuando hay agujeros (cabecera + alturas + pesos de siempre + un `u32` de secciones + un bit por vertice). Sin agujeros se sigue escribiendo la version 1, byte a byte la de antes; se leen las dos. Un motor anterior no abre un terreno con agujeros.
- **Capas triplanares**: `TerrainLayer::triplanar` y `triplanar_sharpness` (1..16, 4): la capa (color, su segunda escala y su normal map, con whiteout) se proyecta por los tres ejes y se mezcla por la normal; en llano solo se lee la proyeccion de arriba (cuesta lo mismo que plana) y los ejes con peso < 0.003 no se leen. **Modo compatible: biplanar** (como mucho dos proyecciones, sin costura).
- **Mezcla por altura**: `Terrain::height_blend` y `blend_contrast` (0 suave .. 1 corte duro, 0.6), y por capa `height_map` (imagen en gris de Assets, canal R; boton *Altura...* en *Texturas de las capas*), `height_from_alpha` (el alfa de su textura de color), `height_scale` y `height_offset`. La formula del TerrainLit de Unity, igual en `terrain.frag` y en la CPU (`terrain::heightBlendWeights`): gana la capa mas alta dentro de la transicion, las que no estan pintadas no aparecen y los pesos suman 1. La altura va en el alfa del array de color (la cache BC7 la distingue por contenido; sin mapa de altura, el array y su cache son los de antes). En el `TerrainGrid` (sus teselas la heredan).
- Triplanar y mezcla por altura van en otra variante de `terrain.frag` (constante 21, `kTerrainLayersPlus`): los terrenos sin ellos no pagan nada.
- **API de scripts** (tabla `Terrain`, `WorldApi.cpp`; SDK regenerado): `Terrain.setHole(posicion, radio, agujero = true)` (devuelve los vertices cambiados y rehace colision, NavMesh y hierba), `Terrain.isHole(posicion)` y `Terrain.clearHoles([entidad])`. Solo los terrenos activos ya cargados (las teselas de un Terreno grande, si estan). Al parar los scripts (salir de Play) cada terreno vuelve a los agujeros que tenia (`TerrainData::copyHolesFrom`). `ScriptSystem::setTerrainStore` (editor, reproductor y servidor).
- Pruebas: `CramionTerrainTests` (mascara, regla de triangulos, archivo v1/v2 y fotos, pincel, rayos, colision de Jolt: una caja cae por el agujero y la de al lado no, raycast de la fisica, tapar y rehacer; pesos de la mezcla por altura, escena y teselas), `CramionNavigationTests` (la NavMesh rodea el agujero), `CramionApiWorldApiTests` (tabla `Terrain` y vuelta al parar) y `CramionShaderTests` (variantes 20/21, binding 6, sombra y faldon en el SPIR-V normal y en el compatible).

### Render: lightmaps sin esperas, menos paradas de la GPU y lo diminuto por identidad
- La **histeresis de lo diminuto** (ocultar lo que mide menos de un pixel y volver a 1.25 veces) va por la identidad
  del actor (`ActorMotion::tiny`) en lugar de por su indice: un actor que entra o sale ya no cambia la de los demas.
- `ShadowCascades::kDefaultCasterMargin` (60 m): el margen de las cascadas por defecto ya no esta copiado a mano en
  `VulkanRenderer::updateUniforms`.
- **Atlas de lightmaps con VMA y subida sin esperar**: la imagen va por VMA (como las texturas) y se sube con un
  `UploadBatch` (cola de transferencia si hay) sin bloquear el hilo principal; se adopta al empezar el frame en que
  la GPU termino (1-2 frames sin lightmaps mientras tanto) y el atlas anterior se suelta cuando la GPU deja de usarlo.
  Cada hueco de frame reescribe su set tras su fence (pantalla y sondas). La sonda de la camara no se captura
  mientras sube y el horneado de Reflection Probes lo adopta antes (si no, salian sin lightmaps).
  `CRAMION_LIGHTMAP_SYNC=1`: subida con espera, como antes.
- **Menos `vkDeviceWaitIdle` en pleno juego**: cambiar las sombras locales, la resolucion de render (el presupuesto
  adaptativo la mueve) y el filtrado de texturas espera solo a los frames en vuelo (`waitFramesInFlight`, con tope)
  en lugar de parar toda la GPU (y la cola de transferencia del streaming). `CRAMION_REPLACE_WAIT_IDLE=1`: como antes.

### Interfaz del juego
- **Giro y escala en el RectTransform** (`rotation`, grados sobre el pivote, positivo = antihorario como Unity; `scale`, x e y): los heredan los hijos y se aplican a todo lo que se pinta (imagenes, 9-slice, texto, mascaras) y al raton (se prueba con la transformacion inversa: un boton girado 45 grados responde en su rombo). Los Layout Group no los ven (como en Unity). Los multiplos de 90 grados son exactos (un rectangulo girado 90 sigue siendo un scissor). `UiSystem::xformOf` y `screenBoundsOf`; `Entity.uiScreenRect` da ahora la caja que contiene al elemento girado. En la vista Juego del editor, lo girado se selecciona con su contorno real (sin asas de esquina; el tamano, en el Inspector). Desde los scripts: `Entity.uiRotation` y `Entity.uiScale`.
- **Mas eventos del puntero** en `UIEventTrigger`: `on_pointer_down` / `on_pointer_up` con cualquier boton (`button` 0 izquierdo, 1 derecho, 2 central; el soltar lo recibe el que se pulso, `other` = el de debajo), `on_middle_click`, `on_long_press` con `long_press_time` (0,5 s; despues ya no hay clic), y los de la navegacion: `on_select` / `on_deselect` (teclado, mando, clic en un Canvas con navegacion o `UI.select`; `other` = el anterior / el nuevo) y `on_submit` / `on_cancel`, que suben al padre mas cercano que los tenga (un menu recibe el Cancelar de sus botones). La rueda, entrar, salir, arrastrar y soltar siguen como estaban. El evento que se esta entregando, con todos sus datos (posicion, boton, rueda, other), en `UI.pointerEvent()` para los Visual Scripts (cada manejador ve el suyo aunque lleguen varios en un frame; fuera de un evento, el ultimo).
- **Navegacion con teclado y mando** (como los Selectable de uGUI): `UICanvas.navigation` (apagada por defecto), `first_selected`, `selection_color` y `selection_width` (contorno del seleccionado). Seleccionables: Button, Toggle, Slider, InputField, Dropdown y lo que tenga el componente nuevo **`UINavigation`** (modo automatico, solo horizontal, solo vertical, explicito con arriba/abajo/izquierda/derecha, o ninguno; `wrap` para dar la vuelta). El vecino automatico usa la puntuacion de Unity (producto escalar / distancia al cuadrado desde el borde). Entradas por defecto: flechas y WASD (`ui.NavWasd`), Enter/Espacio, Escape; cruceta, stick izquierdo (`ui.NavStickThreshold`), A y B; mantener una direccion repite (`ui.NavRepeatDelay`, `ui.NavRepeatRate`). Ademas las Input Actions `UINavigate` (Axis2D) / `UISubmit` / `UICancel` (o `Navigate` / `Submit` / `Cancel`) si el proyecto las tiene. Slider: su eje cambia el valor (10 % o 1 con enteros); Dropdown: Enviar abre, arriba/abajo y Enviar eligen, Cancelar cierra; InputField: Enviar le da el foco, mientras se escribe las flechas son del campo y Escape le quita el foco; Scroll View con UINavigation: las flechas lo desplazan hasta el borde. El raton no rompe la seleccion (un clic selecciona ese control sin contorno y el teclado sigue desde ahi). Un submenu que se cierra devuelve la seleccion al primer seleccionado del Canvas que quede (si tiene `first_selected`; si no, la siguiente direccion elige el de arriba a la izquierda). Lo que tiene escala 0 no se selecciona (tampoco recibe el raton). Sin ningun Canvas con navegacion no se leen ni el teclado ni el mando, y en el frame en que aparece uno no se navega (el Escape que abre el menu de pausa no le llega como Cancelar). `UI.select` de un control cuyo Canvas (o panel) se acaba de activar lo elige en el siguiente update, tambien sin navegar ese frame. `ui.NavigationInput` apaga todo. Scripts: `UI.select(e)`, `UI.selected()`, `UI.navigate("up|down|left|right|submit|cancel")`.
- **Relleno de UIImage** (Image Type = Filled de Unity): `fill_method` (Horizontal, Vertical, Radial 90, Radial 180, Radial 360), `fill_origin`, `fill_clockwise`, `fill_amount` (0..1, `Entity.fillAmount`). Con color liso, textura, atlas, 9-slice, "mantener proporcion" y giro.
- **Mascaras con forma**: `UIMask.shape` = Rectangulo (como antes), Elipse (la inscrita) o Sprite (alfa de `texture` o de su UIImage, con `alpha_threshold`); `show_graphic` = false deja su imagen solo como forma. Elipse y sprite recortan tambien su propia imagen y el raton. Tecnica: recorte en la CPU de la geometria (Sutherland-Hodgman contra piezas convexas; elipse de 16 a 96 lados, sprite con marching squares sobre su alfa reducido a `ui.MaskSpriteSize` = 64), con uv y color interpolados; igual en el editor, el juego, Android y los Canvas del mundo, anidado y girado. Coste: cero si no se usa; con mascara, proporcional a los vertices de lo recortado; la forma se cachea por elemento. Bordes sin antialias (como el Mask de stencil de uGUI). Un rectangulo sin girar sigue siendo un scissor.
- **Texto**: `auto_size` con `font_size_min` / `font_size_max` (busqueda binaria con cache; el render mide a 32 px y escala), `overflow` = Desbordar (como antes), Cortar o Elipsis ("..." al final de lo que se ve y en las lineas mas anchas), iconos en linea `<sprite=nombre>` (`sprite_folder/nombre.png` del tamano de la letra) y enlaces `<link=id>texto</link>` con `on_link` (al `link_target` o al propio objeto; el id llega como texto). La colocacion de lineas pasa al nucleo (`ui::layoutCommand`, la misma que tenia el render) para que el raton de los enlaces y las pruebas midan lo mismo que se pinta.
- **`UICanvasGroup`** (como el CanvasGroup de uGUI): `alpha` multiplica la opacidad de todo lo de dentro (0 = no se pinta), `interactable`, `blocks_raycasts` e `ignore_parent_groups`. `Entity.groupAlpha` (a un elemento de la interfaz o un Canvas sin grupo se lo pone; a un objeto 3D, no).
- **Tweens** (`ui/Tween.h`, como DOTween/LeanTween): `Tween.move`, `scale`, `rotate`, `size`, `alpha`, `color` (en la interfaz: RectTransform, grupo, imagen o texto; en cualquier objeto: posicion, escala y giro locales) y `Tween.value(desde, hasta, segundos, funcion)`. Opciones: `ease` (linear e in/out/inOut de Sine, Quad, Cubic, Quart, Expo, Back, Elastic y Bounce; acepta "outBack", "easeOutBack", "out_back"), `delay`, `loops` (-1 sin fin), `loopType` ("restart" o "yoyo"), `realtime` (sigue en pausa), `relative`, `from`, `onComplete` (funcion o nombre de metodo) y `target`. Secuencias: `Tween.sequence`, `append`, `join`, `insert`, `interval`, `callback`. Control: `kill(id, completar)`, `killAll(entidad)`, `pause`, `resume`, `isPlaying`, `onComplete`, `count`, `evaluate(curva, t)`. Un tween cuyo objeto se destruye se para solo (sin callback); todos se paran al salir de Play.
- Inspector por la reflexion (los campos nuevos solo salen cuando aplican: relleno, auto-size, forma de sprite, navegacion explicita); `UICanvasGroup` y `UINavigation` registrados en *UI*. SDK de C++ regenerado (`Tween::move(...)`, `UI::select(...)`, `entity().setUiRotation(...)`...) y manual: pagina nueva *Interfaz del juego (UI 3.0)* (`docs-src/pages/ui-juego.html`), intros de los componentes en `DocGen.cpp` y paginas `cpp-tween` / `cpp-ui` en `gen_cpp_api.py`.

### Navegación: malla horneada, enlaces, áreas con coste y tipos de agente
- **Malla horneada (`<escena>.crnav`)**: *Ventana > Navegacion > Hornear* (o el boton del Inspector del volumen, o la herramienta MCP `bake_navmesh`) guarda la malla de todos los tipos de agente junto a la escena: binario versionado (cabecera `CRNV` v1), indice y baldosas comprimidos con zstd (cada baldosa aparte, con su huella FNV-1a) y, por baldosa, el **hash de sus entradas** (colliders y terrenos que la tocan, volumenes, modificadores y enlaces de su zona, ajustes de la malla y del tipo de agente). Lo cargan el editor al abrir la escena (y en Play), **CramionPlayer** (tambien al cambiar de nivel con `Scene.load`) y el **servidor dedicado**: la baldosa cuyo hash coincide entra al momento; la que no, **se genera como siempre** (una escena que cambio despues de hornear nunca usa una malla vieja). La generacion en tiempo real y los obstaculos dinamicos siguen igual, encima. Con World Partition, volver a hornear conserva las baldosas de lo que no esta cargado. Un `.crnav` roto, cortado o de una version mas nueva no se usa (la consola dice por que) y una baldosa con los datos rotos se genera sola. Va con el juego exportado (la exportacion ya empaqueta todo `Assets`). *Borrar horneado* y *Reconstruir todo* vuelven a generar. CVar `nav.UseBakedMesh` (1; 0 = se genera siempre).
- **Enlaces (`NavMeshLink`, el Off-Mesh Link / NavLinkProxy)**: inicio y fin locales a la entidad, ancho (una conexion por metro, hasta 8), uno o dos sentidos, area y coste propio. Los agentes lo cruzan **en linea recta** a su velocidad y avisan con **`OnNavLinkStart` / `OnNavLinkEnd`** (scripts de C++: `onNavLinkStart(const NavLinkEvent&)` / `onNavLinkEnd`, con el enlace, desde, hasta y el area; Visual Scripts: evento **On Nav Link** Start/End/Any; mensajes `OnNavLinkStart/End` con `{type, link, from, to, area}`); `entity().isOnNavLink()` mientras cruza. Si DetourCrowd sube al agente a un enlace por su cuenta, se sigue igual (y con los mismos eventos). *Crear > Navegacion > Enlace de navegacion*; gizmo con el arco, los extremos, el ancho y una flecha si es de un sentido; en la malla (P) las conexiones enganchadas.
- **Areas con coste**: tabla del proyecto en `ProjectSettings/Navigation.json` (hasta 14 ademas de *Suelo* y *Evitar*, con nombre y coste por metro; *Ventana > Navegacion > Areas*). El `NavModifier` tiene la zona nueva **Area del proyecto** (marca su caja con un area; si el area no existe no hace nada). Cada `NavAgent` tiene sus **costes y mascara** (*Tipo y areas*: lista de areas con su coste o *Se puede pisar* desmarcado). `Navigation.setAreaCost` cambia el coste en el juego (al parar el Play del editor vuelven los del proyecto). La malla se pinta del color de cada area.
- **Tipos de agente** (nombre, radio, altura, escalon y pendiente): el principal (los valores de siempre, con nombre, *Humanoide*) y hasta 15 mas; **una malla y una multitud por tipo**. `NavAgent.agent_type` y `CrowdSpawner.agent_type` eligen el tipo (vacio o desconocido = el principal). *Ver malla de* elige que malla se dibuja.
- **API de scripts** (y SDK de C++ por `Api.gen.h`): `Navigation.agentTypes()`, `areas()`, `areaCost(area)`, `setAreaCost(area, coste)`, `isReadyFor(tipo)`, `findPathFor(filtro, desde, hasta)`, `projectPointFor(filtro, punto, radio)`, `randomPointFor(filtro, centro, radio)`, `raycastFor(filtro, desde, hasta)` (filtro = nombre del tipo o `{type, avoid = {areas}, costs = {area = coste}}`), `bakeStatus()`; `entity.navAgentType`, `entity.isOnNavLink`. En C++ ademas `Script::onNavLinkStart/onNavLinkEnd` y `struct NavLinkEvent`.
- **MCP**: `bake_navmesh`, `navmesh_state` y `set_navigation_settings` (tipos de agente y areas).
- **Sin nada de esto, todo como antes**: sin `.crnav` la malla se genera al abrir la escena; sin areas ni tipos hay una sola malla (Suelo y Evitar) y `Navigation.json` se escribe igual que antes (las claves nuevas solo aparecen si se usan); las escenas, prefabs y `.crdata` de antes cargan igual (campos nuevos al final, con su valor neutro). Sin activar nada no cambia ninguna conducta: la optimizacion por visibilidad de DetourCrowd solo se quita a los agentes con costes propios o cuando el proyecto tiene areas (no mira los costes y cortaria por un area cara).

### Red: RPC por objeto, mensajes no fiables, replicación por deltas y Jugar en red
- **RPC por objeto.** `entity:rpc(nombre, destino, fiable, ...)` en un objeto de red; destino `"Servidor"`,
  `"Dueno"`, `"Todos"`, `"Otros"` o el id de un jugador. Llega a los scripts de ese objeto en los jugadores a los que va:
  C++ `onRpc("Nombre", [](const Value& args, std::uint32_t de) {...})` o `onNetRpc(nombre, args, de)`, Visual Scripting
  evento *On Net RPC* (filtro por nombre; salidas Nombre, Argumentos, De). Siempre pasa por el servidor, que valida quien
  lo pide (por defecto solo el dueño del objeto; `Network.rpcPermission(nombre, "cualquiera"|"servidor"|"dueno")` y el
  campo *RPC públicos* del `NetworkObject` lo abren), su tamaño (`net.RpcMaxBytes`) y cuantos manda cada conexion por
  segundo (`net.RpcRateLimit`, rafagas del doble). Sin partida, el RPC se ejecuta en local (un mismo script para jugar
  solo). Los rechazos salen como aviso en la consola del servidor (uno por segundo de cada RPC y jugador).
- **Mensajes no fiables y secuenciados.** `Network.send(nombre, datos, destino, modo)` con modo `"fiable"` (por
  defecto, lo de siempre), `"nofiable"` o `"secuenciado"` (no fiable y solo el mas nuevo de cada nombre y remitente;
  los viejos que llegan tarde se tiran). Canales de ENet aparte (no atascan a los fiables).
- **Replicacion por deltas (protocolo 3)**, con `net.Replication 1` o `Network.configure{replication = true}` en
  el servidor y en los clientes: el servidor manda instantaneas con solo lo que cambio respecto al ultimo estado que
  *cada* cliente confirmo (ack con mascara de 32), posicion cuantizada (`net.PositionPrecision`, 1 mm) y giro en
  *smallest three* (`net.RotationBits`, 10 bits), con un presupuesto de bytes por segundo por conexion
  (`net.BandwidthBudget`) repartido por prioridad (distancia al jugador `net.PriorityDistance`, *Prioridad* del
  `NetworkObject` y tiempo esperando) y relevancia (`net.InterestRadius` o la *Relevancia* del objeto). Si cliente y
  servidor no usan el mismo protocolo, la conexion se rechaza con el motivo claro (`onDisconnected`).
- **Capacidades.** Un servidor 3.0 anuncia lo que sabe hacer al final del Welcome y el cliente 3.0 contesta
  (Hello); con un servidor o cliente anterior (o un servidor propio que hable el protocolo 2) los mensajes con modo van como
  `sendFast` y los RPC dan un error claro ("el servidor usa una version anterior del motor y no entiende RPC").
- **`Network.configure`, `Network.settings`, `Network.protocol`** y mas contadores en `Network.stats()`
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
- **Compatibilidad**: protocolo 2 por defecto. Unico cambio en el cable sin activar nada: el Welcome de un servidor 3.0 lleva 4 bytes mas
  al final (las capacidades), que un cliente 2.7 no lee; el cliente 3.0 solo manda su Hello si el Welcome los traia.
  Un cliente 2.7 en un servidor 3.0: el servidor espera su Hello 2 s y luego le manda lo de antes.
- Escenas, prefabs, `.crdata`, scripts y mundos: sin cambios de formato (dos campos nuevos con valor por defecto).
- Sin hacer todavía (el diseño está en `red.html#prediccion`): prediccion del cliente con reconciliacion y
  compensacion de lag por hueso.

### Prefabs anidados y variantes
- **Prefabs anidados** (`Prefab.h`, `PrefabNesting.cpp` nuevo): un registro de `"entities"` con `"nestedPrefab": {"uuid", "path", "name"}` es una instancia de otro prefab guardada como enlace, con sus diferencias en `"patches"` (campos, componentes añadidos o quitados, entidades borradas; los hijos añadidos son registros propios cuyo padre es una entidad del anidado). Cambiar el prefab hijo llega a todos los que lo usan y a sus instancias en las escenas. Los ids de las entidades anidadas se derivan del id de la raíz del anidado y del suyo en el hijo: son estables al guardar y al cambiar el hijo, así que los `PrefabLink` y los cambios propios de las instancias siguen valiendo. Al crear o aplicar un prefab, las instancias que tiene dentro se guardan como enlaces solo con **`prefab.SaveNested`** (apagada por defecto: sin ella se siguen guardando como copias sueltas, como antes).
- **Variantes**: `"variantOf": {"uuid", "path", "name"}` arriba del todo. La variante tiene las entidades de su base (mismos ids) con sus diferencias más las suyas; los cambios de la base llegan salvo lo sobrescrito; se pueden encadenar (variante de variante). Un ciclo (variantes en círculo o un prefab dentro de sí mismo, aunque sea a través de otros) se rechaza con un error y el archivo no se toca.
- **Mismo resultado en todas partes**: `readPrefabFile` devuelve el documento ya resuelto (plano, como los de siempre), y también lo resuelven `instantiatePrefab(texto)`, `syncInstance`, `recordOverrides`, `parsePrefabText` y `parsePrefabDocument` (plantilla compilada, `Scene.instantiate`, `Scene.instantiateAsync`, pool). Su `"revision"` mezcla la propia con la de lo que usa: cambiar un hijo o la base deja atrás a las instancias y `syncOutdatedInstances` las pone al día. Las cachés de texto y de plantillas (`ScriptSystem::prefabText`, la de `SceneStreamingApi`) se vacían cuando se escribe un `.crprefab` (`ecs::prefabWriteGeneration`), porque un prefab con anidados cambia aunque su archivo no.
- **Aplicar guarda al revés**: lo que difiere de la base o del anidado queda como diferencia y lo demás se sigue heredando. Una variante conserva su nombre al aplicar.
- **Editor**: *Crear variante* en el menú de un `.crprefab` del Proyecto, en el «...» de la barra azul de la instancia y en Jerarquía → Prefab (la instancia pasa a la variante con sus cambios propios como diferencias); *Abrir la base*, *Desvincular de la base* (la variante pasa a ser un prefab normal con lo que tenía); Jerarquía → Prefab → *Abrir prefab anidado* y *Desvincular prefab anidado*. En el **Inspector**, los campos con cambio propio llevan una barra azul a la izquierda y, con clic derecho en la etiqueta, *Revertir* / *Aplicar al prefab* / *Aplicar a la base* (en la pestaña del prefab: las diferencias respecto a la base o al anidado, con *Revertir al valor de la base* y *Aplicar a la base*).
- **DataPacks y exportación**: los enlaces llevan el UUID del prefab usado, así que `collectDependencies` ya mete los hijos y las bases; la exportación del juego empaqueta Assets entero. El editor y el jugador publican dónde está cada prefab (`ecs::setPrefabLocations`) para los enlaces que no estén en su ruta relativa (DataPacks montados, archivos movidos).
- Retrocompatible: un `.crprefab` sin `nestedPrefab` ni `variantOf` se lee tal cual (ni se parsea: solo se buscan las dos claves) y se escribe igual que antes.
- Guardar datos de Blueprint en una variante o un prefab con anidados ya no lo aplana; un prefab que no se puede resolver (base que falta o ciclo) no se instancia ni borra entidades de sus instancias. Pruebas: `CramionPrefabTests`.
- **Revertir y aplicar sueltos tambien los cambios de estructura** (`Prefab.h`): un componente anadido en la instancia (`id|+Comp`: revertir lo quita), uno quitado (`id|-Comp`: revertir lo vuelve a poner con los valores del prefab) y una entidad borrada (`id|-`: revertir la recrea con lo que colgaba de ella; aplicar la borra del prefab con sus hijos, o de la base / del anidado con *Aplicar a la base*, y la variante deja de guardar esa diferencia). En el **Inspector**: la cabecera de un componente anadido lleva la barra azul y su menu (clic derecho o «⋮») trae *Revertir (quitarlo)* / *Aplicar al prefab* / *Aplicar a la base*; debajo de la barra de la instancia salen los **componentes quitados** de la entidad y sus **hijos borrados**, cada uno con *Revertir*, *Aplicar* y *Aplicar a la base* (`prefabStructureOverrides`).
- **Borrar una parte anidada entera**: la raiz de un prefab anidado borrada sale como *Hijo borrado* de su padre (en una instancia y en la pestana del prefab) y no ofrece *Aplicar a la base* (dejaria vacio al anidado; por codigo o por MCP se rechaza con un mensaje claro y sin tocar el archivo). *Aplicar* la quita del prefab que la contiene (el enlace y sus entidades); *Revertir* en la pestana la vuelve a poner bajo su padre y en su sitio del prefab que la contiene. Si esta dentro de otro anidado (o viene de la base de una variante), *Aplicar a la base* la borra de ese prefab.
- **Aplicar a la base con referencias de fuera**: un valor que apunta a una entidad que no esta en la base o en el anidado (una de fuera de la parte anidada, una propia de la variante) queda vacio alli, con un aviso en la Consola; en el prefab que la contiene sigue como diferencia (como hace Unity).
- **Marcas en vivo en la pestana del prefab**: las diferencias respecto a la base o a los anidados se calculan sobre lo que hay en la pestana, sin guardar (`parsePrefabBaseline` + `prefabStageOverrides`), y se rehacen con cada paso de deshacer, deshacer y rehacer. Revertir en la pestana tambien recrea una entidad de la base que se borro y quita un componente anadido.
- **Iconos propios**: en la Jerarquia, la raiz de una parte anidada lleva su icono (una caja dentro de otra, lila; al pasar el raton, de que prefab viene), tambien las que estan dentro de otro anidado o vienen de la base de una variante (`prefabNestedRoots`, en cache por prefab: una fila no resuelve nada); en el Proyecto, las variantes llevan el suyo (la caja de la base y la suya) en la vista de lista y como insignia en la cuadricula. Saber si un `.crprefab` tiene estructura ya no lee su texto tras cada cambio de la base de datos: mira su fecha y su tamano.
- **Cambiar la base de una variante** (`setPrefabVariantBase`; *Cambiar la base* en el «...» de la barra de la instancia y en el menu del `.crprefab` del Proyecto): la variante da lo mismo que antes; lo que coincide por id con la nueva base pasa a heredarse y lo demas queda como diferencias o entidades propias. Si la raiz de la nueva base tiene otro id, la raiz de la variante toma el suyo y las instancias de las escenas lo siguen al ponerse al dia (`syncInstance`). Se rechaza un ciclo (la nueva base es o usa la variante) sin tocar el archivo.
- **Anidar desde fuera** (`addNestedPrefab`): un prefab gana una instancia enlazada de otro bajo una de sus entidades, comprobando ciclos antes de escribir.
- **Herramientas MCP** nuevas: `prefab_create_variant` (de un `.crprefab`, con `name` opcional que nunca pisa un archivo, o de una instancia), `prefab_set_base`, `prefab_detach_variant`, `prefab_nest`, `prefab_unlink_nested`, `prefab_overrides` (claves con su tipo y descripcion, y nombre y padre de las entidades borradas; en la pestana del prefab, las diferencias en vivo), `prefab_override` (revert / apply / apply_base de una clave suelta), `prefab_apply` y `prefab_revert`. Los prefabs se buscan por UUID, luego por ruta y luego por nombre.
- **Un hijo editado fuera del motor ya no deja viejos a sus padres**: las caches por fecha de `Scene.instantiate` / `instantiateAsync` / pools (`SceneStreamingApi`) y la de texto de los scripts (`ScriptSystem::prefabText`) guardan, para un prefab con anidados o variante, los archivos que usa y un sello de sus fechas (`readPrefabFile(file, &deps)`, `prefabFilesStamp`). Un prefab de los de siempre no paga nada (sin dependencias, sin stats de mas).
- *Crear variante desde la instancia* ya no se puede sobre la raiz de la pestana de un prefab (es el prefab, no una instancia suya).

### Assets: grafo de dependencias, exportar solo lo usado y borrado seguro
- **Grafo de dependencias de los assets** (como el Reference Viewer de Unreal o las dependencias de Unity; `asset/AssetDependencies.h`, `AssetDependencyGraph`): por cada archivo de `Assets/`, lo que usa y quien lo usa (indice inverso). Se sacan los UUID de los JSON del motor (escenas, prefabs, materiales, Animator, VFX, dialogos, FSM, Behavior Trees, Visual Scripts y Blueprints `.crgraph`, Shader Graph, tilesets, UI...), las rutas entre comillas (tambien relativas a la carpeta del archivo: el `#include` de un shader o de un script), las carpetas que se leen enteras (teselas de un `TerrainGrid`), los hermanos por convencion (`.crbake`, `.crrefl`, `.crnav` y `.cells/` de una escena, el `.crgraph` de un prefab, `.meta`, `.crsprite`, `.crclipmeta`), el original de un `.crdata` (no se exporta) y, como **heuristicas marcadas**, los literales de los scripts de C++ y los nombres sueltos de escenas, prefabs o dialogos (`Scene::load("Nivel2")`, `Dialogue.start("Mercader")`; tambien la ruta sin extension, `"Dialogos/Tienda"`). Los valores de campos de texto (`name`, `tag`, `layer`, `text`...) no cuentan. Las rutas que se nombran y no existen quedan como **referencias rotas**.
- Se construye en un hilo de disco al abrir el proyecto con su cache `Library/AssetDependencies.json` (solo se leen los archivos con otra fecha o tamano; varios hilos) y se pone al dia con lo que ve el vigilante de `Assets/` (sobre una copia: la de ahora sigue sirviendo). Al cerrar el proyecto se guarda.
- **Buscar referencias** (menu del Proyecto, en archivos y carpetas): ventana *Referencias de assets* con *Lo usan*, *Usa*, *Referencias rotas*, cuanto arrastra con todo lo que usa, filtro, doble clic para navegar y lo cambiado con el editor cerrado.
- **Borrado seguro**: la ventana de borrar lista quien de fuera usa lo que se borra (tambien con los `.h`/`.cpp` hermanos marcados), el boton pasa a *Borrar igualmente* e Intro deja de borrar; *Cancelar y ver las referencias*. Ya no recorre las carpetas en cada frame (se calcula una vez por peticion). MCP `delete_file`: si algo lo usa, no borra y devuelve la lista, salvo con `force`.
- **Exportar solo lo usado** (*Configuraciones de compilacion > Assets*, `BuildConfig::export_only_used`, **apagado por defecto**): el `.crpack` lleva las escenas de la compilacion marcadas (ninguna = todas) y la inicial (la misma que elige la exportacion) con todo lo que usan, `Resources/` (a cualquier profundidad), `Mods/`, `TexturePacks/`, `Presets/`, la lista *Siempre*, lo que nombran los ajustes de `ProjectSettings/` que lee el juego (no los del editor: `BuildConfigs.json` -las listas de las otras configuraciones no cuentan-, `ModelMaterials.json`, `Packages.json`, favoritos y vistas) y el archivo del proyecto, lo que el reproductor carga por su nombre (la interfaz tactil de `UI/Pixel/`), los literales de los scripts de C++ y de los Visual Scripts, y los scripts de C++. *Ver que quedaria fuera* antes de exportar (con las mismas raices que la exportacion); al exportar, el registro dice que se quedo fuera (los mas grandes primero) y cuanto se ahorra, el mensaje final lo resume y la lista entera queda en `Library/ExportAssets.txt`. Una escena de la lista que ya no existe (renombrada o borrada) sale en naranja para quitarla y el informe y el mensaje final la avisan. Las texturas comprimidas (`TextureCache/`) de los materiales que se quedan fuera tampoco van. Sin grafo (fallo), va `Assets/` entero como siempre.
- **Cambios con el editor cerrado**: al abrir, la Consola cuenta lo nuevo, lo cambiado (de contenido: un archivo guardado igual no cuenta) y lo borrado desde la ultima vez, con las referencias rotas que dejo; los originales de modelos (FBX, glTF...) cambiados se avisan (fechas de la sesion anterior en `Library/SourceStamps.json`) y con la CVar `editor.assets.ReimportOnOpen` (apagada) se reimportan al abrir.
- **Recarga en caliente de lo que faltaba**: ajustes de hojas de sprites (`.crsprite`) e imagenes de sprites, tilesets (`.crtileset` y su imagen), imagenes de la interfaz del juego (al momento, sin esperar al sondeo), capas de los terrenos (color y normal: `TerrainPass::reloadLayerFile`) y cielos HDR (`RenderSync::reloadEnvironment`). Lo que hay que recargar al cambiar una imagen lo dice quien la usa (`hotReloadTargets`).
- **Git LFS**: la plantilla de `.gitattributes` incluye mas imagenes (BMP, GIF, TIFF, DDS, KTX, WebP), modelos (Blend, DAE, 3DS, PLY, STL, VOX), audio (FLAC, AIFF), video (WebM, MOV, MKV, AVI, OGV, M4V), fuentes y los binarios del motor (`.cranim`, `.crbake`, `.crrefl`, `.crnav`, `.crterrain`, `.crwpack`), y saltos de linea normales para mas formatos de texto. *Completar .gitattributes* (ventana de Git) anade solo lo que falta. **Bloqueos** (`git lfs lock/unlock`, *Actualizar bloqueos* con su dueno) en el menu del Proyecto si el proyecto esta en un repositorio con `git-lfs`.
- MCP: `asset_dependencies {path, recursive, include_sources}` y `asset_references {path}` (ruta, carpeta o UUID).
- Pruebas: `CramionAssetGraphTests` (nueva, sin GPU: proyecto sintetico en una carpeta temporal) y `CramionBuildConfigTests` (los campos nuevos).

### Editor: recuadro, ajustes al mover, Consola, filtro de la Jerarquía, disposiciones, escala y atajos
- **Seleccion por recuadro en la vista Escena** (como Unity/Unreal): arrastrar con el boton izquierdo desde un sitio libre (fuera del gizmo, de las asas y de los botones de la vista). Sin teclas sustituye la seleccion, **Mayus suma** y **Ctrl alterna**; `Esc` lo cancela; con menos de 4 px de arrastre no hay recuadro (el clic sin arrastrar elige como siempre). Por defecto elige la **raiz** de lo que toca, como el primer clic; las luces, camaras, decals, particulas, agua y camaras de cine entran por la posicion de su icono (con los gizmos a la vista). En *Editar > Preferencias > Vista de Escena*: que entre lo que **toca**, lo que queda **entero dentro** o **segun la direccion** (a la izquierda toca, en verde; a la derecha entero, en azul), la raiz o la pieza, y apagarlo (arrastrar vuelve a no hacer nada).
- **Ajuste a vertice** (mantener `V`): el gizmo se esconde y un cuadrado marca el vertice de la seleccion mas cercano al raton (de la malla en memoria; sin malla, las esquinas de su caja o el pivote); con el raton sobre el, arrastrar mueve la seleccion para que ese vertice caiga en el vertice de otro objeto bajo el raton (radio en Preferencias, 24 px) o, sin ninguno cerca, en el plano de la pantalla. Un paso de deshacer por arrastre (y, con la grabacion automatica de claves, su clave de posicion, como el gizmo).
- **Ajuste a superficie** (mantener `Ctrl+Mayus` mientras se arrastra el gizmo de mover): la caja de la seleccion se apoya por la cara que mira a la superficie bajo el raton (triangulos de las mallas en memoria hasta 300 000 por malla, si no su caja; terrenos, salvo con la camara debajo; si no hay nada, el plano y = 0), con el punto y la normal dibujados. Al soltar las teclas el gizmo sigue como siempre.
- **Bajar al suelo** (`Fin` o *Editar > Bajar al suelo*): cada objeto elegido baja o sube hasta apoyar su caja en lo que tiene debajo: cinco rayos (centro y esquinas) desde la mitad de su caja (lo que tiene encima, como una taza en la mesa, no cuenta) y, el que no toca nada, desde encima de la caja; sin contar la seleccion; se queda el suelo mas alto. Hundido en parte en un terreno, sube a su superficie; del todo bajo el (una cueva, un sotano), baja a lo que tenga debajo (el plano y = 0 solo cuenta fuera de los terrenos). Sin nada debajo no se mueve y lo dice la Consola. Un paso de deshacer (y la clave de posicion con la grabacion automatica).
- **Consola**: **hora** de cada linea (`EditorLog::Entry::time_ms`), **Info / Avisos / Errores con su contador** (clic: ocultar o mostrar), **agrupar** las lineas iguales (mismo texto y nivel) con cuantas son, **buscar** sin mayusculas ni tildes, **ir al objeto** (doble clic o menu: por UUID, por nombre entre comillas o parentesis, o los objetos con el script / grafo nombrado; si no hay ninguno, abre el script en la linea que diga, `Jugador.cpp:12`), copiar la linea (`Ctrl+C`) o lo que se ve. Solo dibuja las filas visibles tambien con un filtro puesto (antes, con texto en el buscador, recorria y dibujaba todas). Ya no recorre el log con su mutex cada frame para contar avisos y errores: `EditorLog::total()` y `clears()` son atomicos y solo se copia lo nuevo (`console::Model` mantiene contadores, grupos y filas filtradas al anadir).
- **Filtro de la Jerarquia con cache y prefijos** (como el de Unity): nombre, `t:` componente (nombre o etiqueta del Inspector: `t:Light`, `t:luz`), `l:` capa (nombre o numero), `p:` instancias de prefab (`p:` solo: todas), `-` delante niega, comillas para espacios; todo a la vez, sin mayusculas ni tildes. El resultado se guarda y solo se rehace al cambiar el texto o la estructura del mundo (`World::structureVersion`) o cada segundo (renombrar, cambiar de capa); antes pasaba a minusculas el nombre de todas las entidades cada frame.
- **Disposiciones con nombre** (*Ventana > Disposiciones*): guardar, cargar, sustituir y borrar la colocacion de los paneles (secciones `[Window]` y `[Docking]` del `.ini` de ImGui y que paneles estan abiertos). Se cargan entre frames (`ImGui::LoadIniSettingsFromMemory`).
- **Escala de la interfaz** (*Editar > Preferencias > Interfaz*, 50 % a 300 % sobre la del monitor): letras (`style.FontScaleMain`) y espacios (`ScaleAllSizes` sobre el estilo del tema guardado al empezar).
- **Atajos configurables** (*Editar > Preferencias > Atajos* y `EditorShortcuts.ini`): 28 acciones (guardar, deshacer, Play, herramientas, gizmos, enfocar, claves, borrar/duplicar/copiar/pegar/renombrar, ajustes, bajar al suelo, manual); clic y pulsar la combinacion, *Sin atajo*, *Solo modificadores* (para los que se mantienen), *El de siempre*, *Restablecer todos*, aviso de atajos repetidos; los menus muestran el atajo puesto. El archivo es texto (`accion = Ctrl+Mayus+S`, con las de siempre comentadas); lo que no se entiende se ignora con un aviso en la Consola.
- Pruebas: `CramionEditorUxTests` (nueva, etiquetas `rapidos` y `editor`): rectangulos y proyeccion de cajas, combinar la seleccion, vertice mas cercano, apoyar en superficie, rayos contra cajas y triangulos, bajar al suelo (tambien hundido en un terreno o enterrado del todo), modelo de la Consola (contadores, filtros, agrupado, poda), referencias de una linea, parser y mundo del filtro de la Jerarquia (con su cache), parser y archivo de atajos, preferencias y disposiciones.

### World Partition
- **Rejilla por tamano** (`WorldPartition::auto_grid`, apagada; `auto_grid_ratio`, 1): los objetos que no piden
  rejilla ni tienen la etiqueta de una van a la rejilla (de las sin etiqueta, contando la principal) de celda mas
  pequena en la que caben (tamano x margen); si no caben en ninguna, a la de celda mas grande. El tamano (lado mayor
  en XZ de la caja de mundo del objeto y sus hijos activos) lo mide el editor al guardar, al dar Play y con *Medir
  tamanos ahora*, y queda en `PartitionObject::size` (*Tamano medido*): el juego exportado y el servidor reparten
  igual sin medir. Sin medir, a la principal. Escenas de antes: igual (apagada y `size` 0).
- **Deshacer con celdas entrando**: cuando entran y salen celdas en el editor, el historial ya no calcula las huellas
  del mundo entero en cada frame (`UndoHistory::absorb`): solo registra las entidades nuevas, olvida las que se fueron
  y pone al dia el orden de los hijos; lo demas que haya cambiado sigue pendiente para el siguiente paso. Con el origen
  flotante movido, o con la CVar **`editor.undo.AbsorbCells`** (1, guardada) a 0, como antes (`sync`).

### Vídeo
- **FFmpeg repartido** (`CRAMION_WITH_FFMPEG`): sus DLL (avformat, avcodec, avutil, swscale, swresample y, si estan,
  avfilter, avdevice, postproc) de `CRAMION_FFMPEG_ROOT/bin` (o del prefijo de pkg-config en MSYS2) se copian junto
  al editor con su licencia (`ffmpeg-LICENSE.txt`), entran en el zip de la version (`licencias/FFmpeg-LICENSE.txt`) y
  la exportacion de Windows las copia junto a cada juego (como las demas DLL del editor). En Linux, las `libav*.so`
  de `CRAMION_FFMPEG_ROOT/lib`. Si no se encuentran, aviso al configurar.
- **FFmpeg en Android**: `CRAMION_FFMPEG_ANDROID_ROOT` (carpeta con `<abi>/include` y `<abi>/lib`) llega al
  ExternalProject de cada ABI (`-DCRAMION_WITH_FFMPEG=ON -DCRAMION_FFMPEG_ROOT=<carpeta>/<abi>`), sus `.so` se copian
  junto a `libmain.so` y la exportacion a Android las mete en `lib/<abi>/` del APK/AAB. Un ABI sin FFmpeg va sin el
  (aviso).
- **Politica de dominio para `rtsp://` y `rtmp://`** sin cifrar, como `http://` y `ws://`: CVar
  **`video.StreamInsecure`** (1, guardada): 0 solo este PC, 1 tambien la red local (10/8, 172.16/12, 192.168/16,
  fc00::/7), 2 cualquiera (solo con trucos). Una IP escrita se mira al validar la URL; un nombre, al conectar (todas
  sus direcciones tienen que ser locales). `rtsps://` y `rtmps://`, a cualquier sitio.

### Mandos
- **Android: vibracion del mando** (`Input::setGamepadVibration`): el mando que se uso por ultima vez, con la fuerza
  del motor mayor (variable si el mando lo admite; si no, encendido/apagado). Se para
  al perder el foco y sigue al volver; se para al cerrar.
- **Windows: mandos HID genericos** (ni XInput ni Sony: mandos USB baratos, 8BitDo/Logitech en modo D...): ejes,
  botones y hat leidos con el descriptor HID (`hid.dll` cargada al vuelo), con la disposicion de DirectInput por
  defecto o un mapa del usuario en formato SDL (`CRAMION_GAMEPAD_HID_MAP`, una linea de `gamecontrollerdb.txt` vale).
  Familia `generic`, sin vibracion. `CRAMION_GAMEPAD_HID_GENERIC`: 0 apagado, 1 (por defecto) los que se dicen mando
  (uso HID 5), 2 tambien los joysticks (uso 4: volantes, palancas de vuelo).

### Seguridad: actualizaciones firmadas, código de los paquetes, integridad de los assets y copias de Android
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
  de codigo).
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

### Android y memoria
- **RAM de los modelos con presupuesto** (`AssetManager`, `platform/MemoryPressure.h`): el AssetManager mide lo que ocupa cada modelo en memoria (mallas, texturas, animaciones; lo que RenderSync ya movio a la escena no cuenta) y recuerda cuando se uso por ultima vez. Con un presupuesto (`memory.AssetRamBudgetMB`, o `memory.AssetRamBudgetAuto` segun la RAM del aparato: 256 MB con 2-3 GB, 384 con 4, 512 con 6, 768 con 8, 1 GB con mas) suelta los modelos que nadie mas usa, del usado hace mas tiempo al mas reciente (lo usado en los ultimos 2 s se respeta); si se vuelven a pedir se leen otra vez del `.crdata`. Por defecto sin presupuesto: como antes, nunca se suelta nada.
- **Avisos de memoria baja en Android**: `onLowMemory` llega por la glue (`APP_CMD_LOW_MEMORY`) y `onTrimMemory` se lee cada 2 s con `ActivityManager.getMyMemoryState().lastTrimLevel` (NativeActivity no recibe la llamada de Java). Moderado (`RUNNING_MODERATE`, `UI_HIDDEN`): se sueltan los modelos libres sin usar en 30 s; bajo (`RUNNING_LOW`, `BACKGROUND`) y critico (`RUNNING_CRITICAL`, `COMPLETE`, `onLowMemory`): todos los libres y `mallopt(M_PURGE)`. CVar `memory.TrimOnPressure` (encendida). Se avisa en el log (`[Memoria] Aviso del sistema...`).
- **Cifras**: el perfilador lleva los contadores "RAM modelos (MB)" y "RAM proceso (MB)", y la linea de `[Rendimiento]` del juego termina con `| RAM modelos N MB (m modelos, s soltados, presupuesto ...) | RAM proceso N MB` (al final: lo de antes no se mueve).
- **Informe de cierre completo en Android**: el manejador de senales escribe como el de Linux: motivo, donde fallo (modulo + desplazamiento + funcion), direccion del acceso, contexto (`setCrashContext`), memoria (`/proc/meminfo`, `VmRSS`), la pila (`_Unwind_Backtrace` + `dladdr`) y las ultimas 80 lineas del registro (cada linea de logcat va tambien a las migas), en `Crashes/Game_AAAAMMDD_HHMMSS.txt` de los datos de la app, con la marca `Game.pending` para el siguiente arranque. Pila aparte (`sigaltstack`) para los desbordamientos de pila del hilo del juego y `std::terminate` con el texto de la excepcion. `crashBreadcrumb`, `setCrashContext`, `setCrashLogFile`, `pendingCrashReport` y `readCrashReport` ya no estan vacias en Android. Despues sigue el del sistema (tombstone), como antes.
- **Envio de informes de cierre** (`platform/CrashUpload.h`, apagado por defecto): en *Configuracion de compilacion > Informes de cierre* una direccion https del servidor del proyecto (`crash_report_url=` en game.ini). Al arrancar, el juego (Windows, Linux y Android) pone el informe del cierre anterior en una cola (`Crashes/<juego>.upload`) y la envia en segundo plano: POST JSON `{format: "cramion-crash-1", app, version, platform, report_name, report}` con `X-Cramion-Crash: 1`; lo que falla se reintenta en los arranques siguientes (3 veces). En el editor, con la CVar `crash.ReportUrl`, la ventana del informe tiene un boton *Enviar informe*. Sin direccion no se envia nada. Solo https (http solo a este PC).
- **Texturas ASTC 4x4 y ETC2 para Android** (`asset/MobileTextures.h`; opcion *Texturas de movil* del perfil movil, apagada por defecto): al exportar, cada textura (con sus mips, a partir de la BC1/BC7 de la cache del editor o de los pixeles BC del `.crdata`) se pasa a ASTC 4x4 con astc-encoder 5.3.0 de Arm (Apache 2.0, version y SHA-256 fijados) y, si se pide, tambien a ETC2 RGBA8 (codificador propio) para las GPU sin ASTC; van al paquete como `TextureCache/<clave>.astc` / `.etc2` y lo convertido queda en `Library/Cache/MobileTextures`. En el movil, si la GPU lee el formato (se activan `textureCompressionASTC_LDR` / `ETC2` en el dispositivo), la carga sube la textura tal cual (sin decodificar en la CPU, 4 veces menos RAM/VRAM que RGBA8); si no esta o la GPU no la lee, como antes (RGBA8). CVar `render.MobileTextures` para apagarlo. Los `.crdata`, escenas y prefabs no cambian.
- Un solo envio de informes a la vez (dos pulsaciones o arranque + boton ya no mandan el mismo dos veces).
- Pruebas: `CramionMobileTextureTests` (con un bloque ETC2 escrito a mano de la especificacion de Khronos) y `CramionRamCrashTests`.
- **El presupuesto de RAM suelta de verdad** (`platform/MemoryPressure.h`): clientes de RAM (`memory::addRamClient`, `RamClientScope`) que cuentan en la misma cifra y sueltan antes que el AssetManager. RenderSync deja de guardar el asset (`loaded_`) de los modelos sin instancias (`releaseUnusedModels`) y la escena cuenta sus mallas y texturas en la cifra y en el presupuesto (`sceneModelBytes`: la geometria que comparten las variantes de material cuenta una vez). `AssetManager::enforceRamBudget(min_idle_ms, outside_bytes)`; `AssetRamStats` con `scene_bytes`/`other_bytes`.
- **Avisos de memoria baja: mas cosas que soltar**: las texturas en la RAM de los modelos de la escena sin instancias y fuera de la GPU (`RenderSync::releaseIdleTextures`, ya, sin esperar los 30 s de `render.streaming.CpuReleaseSeconds`; 5 s en la pasada del presupuesto), el audio decodificado de los sonidos parados (`AudioSystem::releaseIdleVoices`, `decodedBytes`), las texturas de los sprites sin dibujar (aviso bajo) y la cache de pipelines de Vulkan (aviso critico: a disco y vacia, si no hay subidas en segundo plano en marcha; al guardarla despues se junta con la del disco).
- **`onTrimMemory` al momento en Android sin GameActivity**: el reproductor carga en memoria una clase de Java (`org.cramion.MemoryCallbacks`, dex de 1 KB incrustado, `InMemoryDexClassLoader` + `RegisterNatives` + `registerComponentCallbacks`) que pasa los avisos al motor; el sondeo cada 2 s queda de respaldo (CVar `memory.TrimCallbacks`). **Tambien en segundo plano**: el aviso despierta al hilo del juego (`ALooper_wake`) y `dm::Window::setBackgroundHandler` lo atiende dentro de `pumpEvents` sin volver al bucle (no se dibuja nada sin superficie).
- **Informes de cierre: servidor y permiso del jugador**: `web-api/cramion_api.py` los recibe por proyecto (`POST /api/crash/<proyecto>?key=`; crear proyecto con clave, listar, leer, borrar, clave nueva y borrar proyecto), a disco, con limites de tamano (768 KB por peticion, 512 KB de informe), 20 por hora por IP y proyecto y 500 informes o 64 MB por proyecto; la IP no se guarda; `python3 cramion_api.py selftest`. En el juego exportado no se envia nada sin permiso: dialogo al arrancar tras un cierre (Enviar, Siempre, No, Nunca; `Crashes/<juego>.consent`) y API de scripts `Game.crashReportsEnabled`, `Game.crashReportConsent`, `Game.setCrashReportConsent`. Antes de enviarlo se quitan la carpeta y el nombre del usuario de las rutas (`crash::anonymizeReport`). Sin direccion (por defecto) no cambia nada.
- **ASTC/ETC2 tambien fuera de los modelos**: el exportador convierte las imagenes que nombran escenas, prefabs y scripts (interfaz, sprites, efectos) con su propia clave (`asset::mobileImageKey`, `prepareMobileExportImage`) solo si no pierden nitidez (PSNR premultiplicado >= 40 dB, como la interfaz en BC7; si no, RGBA8 y la cache lo apunta); el juego las sube tal cual en la interfaz (`ImGuiLayer`), los sprites (`SpritePass`, salvo los de filtro de punto) y los efectos (`VfxPass`). Las capas del terreno pasan a ETC2 en el propio movil la primera vez (en segundo plano, cache en los datos de la app, solo el color, PSNR >= 30 dB por capa) y se usan desde el arranque siguiente. Los decals siguen en RGBA8 (su atlas lo llena la GPU con blits).
- Pruebas: `CramionRamCrashTests` (clientes de RAM, cifra de la escena con variantes, texturas soltadas con un aviso, `releaseUnusedModels` con `RenderSync::sync` de verdad sin GPU, audio decodificado, permiso del jugador, anonimizado), `CramionMobileTextureTests` (imagenes sueltas, control de nitidez, capas del terreno en ETC2 con su tope) y `CramionApiCoreApiTests` (el permiso desde los scripts). `web-api`: `selftest` de informes (29 comprobaciones).

### Mundo de bloques y motor de Horizonz 1.0.31
Lo que se hizo en el motor para Horizonz 1.0.31 después de la 2.7.1 (en `main` desde noviembre, sin publicar hasta ahora):
- **Mundo de bloques** (generador Aventura): océanos, naturaleza, ciudades grandes y aldeas en ladera, lianas, ramas, pasto y menas con relieve, terreno lejano, rieles y luces de bloque. Con la misma semilla, lo que se genera ahora no es lo de la 2.7.1 (los chunks ya guardados no cambian).
- **Entradas de cueva** que se recorren andando (bocas en laderas y acantilados, simas y grietas con un túnel que baja hasta las cuevas): `VoxelWorld::cave_entrances` (0 a 2; 1 por defecto, una cada ~175 m y más en las montañas; se guarda en `world.json`). Con 0, el mundo sale como antes.
- **Ids de bloque de 16 bits** (antes 8: no cabían más de 255 bloques): los chunks se guardan en la versión 2 de su formato (`CRVX`); los guardados con 8 bits se leen igual.
- **Scripts**: funciones nuevas en `Voxel` (océano profundo, rieles, señales, bloques ocultos, buscar bloques, cofres de las estructuras y estadísticas del terreno lejano).
- **Interfaz del juego**: las listas desplegables se desplazan arrastrando y eligen al soltar sin haber arrastrado (como en el móvil); un ScrollView empieza a desplazarse pasados 10 px y desde ahí ya no hay clic ni slider debajo del dedo.
- **Android, controles táctiles**: colocados en dp con un editor en pantalla, correr empujando el stick más allá del aro (`stick_sprint_action`, vacío por defecto), girar la cámara arrastrando desde un botón de acción sin soltarlo y escribir con el teclado en pantalla o uno físico.
- **Render**: teselado de los vóxeles, modo unlit, detalle de las mallas para el móvil, ocupación de los vóxeles y agua dentro de las plantas acuáticas. Los **destellos del sol** (estrella, halo y fantasmas) ya no se encienden encima de los bloques: la composición lee la profundidad y solo cuenta el cielo.
- **GPU atascada**: las esperas a la GPU vuelven en cuanto se da por perdida (tras el tope de `CRAMION_GPU_TIMEOUT_MS`, `vkDeviceWaitIdle` podía esperar para siempre al cerrar) y el juego exportado avisa de la GPU perdida (*Aceptar* lo vuelve a abrir con la misma línea de comandos), con un vigilante de 6 s.
- El swapchain ya no falla con la ventana minimizada (área 0); una ventana oculta no dibuja.
- **Android, perfil móvil** (`applyMobileQualityPreset`): con la calidad inicial *Baja* (la de por defecto) no hay sombras del sol y la iluminación es la ligera (sin sombras de contacto ni oclusión del cielo); *Baja* y *Media* escalan con FSR 1 al 67 % y al 75 % de la pantalla, en vez de con TAA como el preset de escritorio. Lo que depende del equipo en el `Graphics.ini` del proyecto (filtrado, tamaño de las texturas, sombras y sesgo de mips) vuelve a automático en el móvil.
- **Banner nuevo del motor** en los juegos exportados: «Game powered by Cramion» sobre negro (`assets/bannerintro.png`).

### Juego exportado: banner a pantalla completa
- **El banner del arranque del juego (CramionPlayer exportado) llena toda la ventana**: antes se dibujaba "ajustado" (contain) sobre un gris azulado (`{12, 14, 17}`) y, al maximizar o en pantallas que no son 16:9, se veian **franjas azuladas** a los lados o arriba y abajo. Ahora se escala para **cubrir** la ventana (cover) sin recortar nunca la parte central de la imagen (el 60 % del centro, `kBannerSafeArea`, siempre cabe), y lo que quede fuera se pinta del **color del borde de la imagen** (media de los pixeles del borde, con su alfa sobre negro): con el banner del motor, negro; con un banner propio de color, ese color. Sin franjas en 16:9, 16:10, 4:3, 21:9, maximizada con barra de tareas ni en movil en horizontal; en proporciones extremas (32:9, movil en vertical) la imagen llena un lado y el resto es del color del borde.
- Igual en los tres caminos que lo pintan: la ventana de GDI+ del arranque en Windows (`LoadingScreen.cpp`, con `WrapModeTileFlipXY` para que el filtrado no oscurezca el borde), la de X11 en Linux y el banner dibujado con ImGui/Vulkan mientras carga la escena (`PlayerMain.cpp`, tambien en Android).
- Codigo comun en `LoadingScreen.h`: `bannerFillRect(ventana_w, ventana_h, imagen_w, imagen_h)` y `bannerEdgeColor(rgba, w, h)`; `LoadingScreen::background()` da el color calculado para que el player use el mismo.
- Pruebas: `CramionBannerTests` (nueva, etiquetas `rapidos editor`): rectangulo centrado, proporcion conservada, cubre la ventana en 10 tamanos habituales sin recortar el centro, tamanos nulos, y color del borde (negro, de color, transparente, 1x1, sin imagen). 17/17 OK.

### Dominio nuevo: cramion.faset.lat
- La web, la Store, la API de paquetes, las comprobaciones de actualización y los enlaces del motor pasan de `cramion.mantraxtools.store`, que ya no existe, a **`cramion.faset.lat`** (editor, Hub, MCP, Package Manager, actualizador, paquetes de la versión, manual, Store y `web-api`). F1 abre el manual en `https://cramion.faset.lat/manual/index.html`.

### CI y calidad: CTest, GitHub Actions, sanitizers y fuzzing
- **CTest**: los ~60 ejecutables de pruebas (`CramionCore/tests`, `tests/native`, `CramionEditor/tests`, `CramionUpdater/tests`) son tests de CTest con etiquetas y tiempo máximo (`cmake/CramionTests.cmake`): `rapidos` (sin GPU, sin ventana, sin Internet, sin sonido), `lentos` (compilan scripts de C++, generan mundos, empaquetan un APK), `editor`, `red` (solo `127.0.0.1`) y `gpu` (`cramion_stereo_check`, `cramion_render_bench`: ventana invisible, nunca en la CI). Objetivo `cramion_tests` (compila todas las pruebas sin GPU) y presets de pruebas `rapidos`, `todas-sin-gpu`, `gpu`, `rapidos-asan`, `fuzz`, `ci-windows`, `ci-linux`: `ctest --preset rapidos`. Todas corren con `CRAMION_TESTS_SILENT=1`: `CramionScriptingTests` ya no abre los altavoces. Manual nuevo: `PRUEBAS.md`.
- **GitHub Actions** (`.github/workflows/ci.yml`): Windows con LLVM/Clang + Ninja + Vulkan SDK (shaders normales y del modo compatible, librerías, pruebas `rapidos` y `cramion_sdkgen` sin diferencias en `CramionCore/sdk`) y Linux con Clang + Ninja (CramionCore, `CramionServer`, `crwpack` y las pruebas del núcleo y del servidor). Caché de compilación con sccache/ccache.
- **Sanitizers** (`-DCRAMION_SANITIZE=ON`, preset `clang-asan`): ASan + UBSan en todo el motor y sus dependencias (`cmake/CramionSanitize.cmake`); CTest pone la DLL de ASan en el `PATH`; supresiones de UBSan solo para terceros (`cmake/ubsan.supp`: ENet, Detour). Apagado por defecto: el build normal no cambia.
- **Fuzzing con libFuzzer** (`-DCRAMION_FUZZ=ON`, preset `clang-fuzz`): `cramion_fuzz_crwpack`, `cramion_fuzz_datapack` (también el contenedor `.crpack`), `cramion_fuzz_scene` (`.crscene`/`.crprefab`), `cramion_fuzz_crdata` y `cramion_fuzz_net` (valores, posiciones y la sesión como servidor y cliente). Cada objetivo escribe sus semillas a partir del formato actual (`--seeds=`). En Windows el build de fuzzing va con el CRT estático (`/MT`), sin DLSS y sin las anotaciones de contenedores de la STL, como la libFuzzer que trae LLVM.
- **Fallos reales encontrados por el fuzzing y ASan, arreglados**:
  - `.crpack`/`.datapack` (`Pack.cpp`): un tamaño enorme en el índice hacía `reserve()` de terabytes (`bad_alloc`, cierre del juego); ahora se reserva como mucho 64 MiB y se corta si lo descomprimido pasa del tamaño del índice (también al extraer: no se llena el disco). Un número de archivos que no cabe en el índice se rechaza antes de reservar. Una ruta con UTF-8 no válido hacía lanzar `std::system_error` a `std::filesystem::path` (cierre): ahora es un paquete dañado.
  - `.datapack` (`DataPack.cpp`): un manifiesto que no es un objeto o con un campo de otro tipo (`"files": 5`) lanzaba `type_error` de nlohmann (cierre): ahora «no es un DataPack», comprobando los tipos sin excepciones. Una ruta absoluta en `files` (`C:/...`, `/...`, `C:relativa`) o con UTF-8 no válido ya no hace fallar el montaje entero: esa entrada se salta y el resto se monta; nada se escribe fuera de `Assets`.
  - `.crdata` y caché de modelos (`ModelCache.cpp`, `CrData.cpp`): los contadores de vectores, cadenas, materiales, texturas, nodos, huesos, animaciones y canales se comprueban contra los bytes que quedan en el archivo antes de reservar (un `.crdata` dañado pedía cientos de GB). El cielo HDR (`readEnvironment`) ya no reserva un tamaño enorme fuera de un `try` (cierre por `bad_alloc`).
  - `CramionApiMeshApiTests`: un `for` sobre `t.get(...).items()` recorría un temporal ya destruido (uso tras liberar).
  - `ModelCache.cpp`: un modelo leido de un flujo sin posicion (`tellg` = -1) ya no se da por truncado.
- **Red**: `NetworkSession::receiveForTest(rol, de, paquete)` procesa un paquete sin red (pruebas y fuzzing; con una sesión abierta no hace nada).
- **SDK de C++ al día**: `Api.gen.h` regenerado con `cramion_sdkgen` (le faltaban `Game.isEditor`, los controles táctiles de `Input`, `Network.sendFast` y funciones nuevas de `Voxel` de 1.0.31); la CI comprueba desde ahora que no se desfase.
- **Dependencias con versión fija**: stb (commit `4e9b368`, el que usaba `build-release`) y FidelityFX FSR 1 (commit `a21ffb8`, FSR 1.0.2) por URL del commit con SHA256, en vez de `GIT_TAG master`. Las demás ya iban a una etiqueta o commit. `THIRD_PARTY_NOTICES.md`: shaderc y SPIRV-Tools (van dentro de `shaderc_shared.dll`, que se reparte con el editor y los juegos), FSR 1, llvm-mingw y los commits de stb/FSR 1; SPIRV-Cross no se enlaza (solo cabeceras en `vendor/include`).
- Pruebas: `CramionApiInputApiTests` cuenta las funciones por módulo (68 de Input con las 12 de los controles táctiles de 1.0.31); `CramionBuildConfigTests` y `CramionAndroidBuildTests` reciben sus argumentos desde CTest (antes fallaban sin ellos); `CramionPackTests` prueba los paquetes y `.crdata` dañados.
- **ASan + UBSan en verde** (`ctest --preset rapidos-asan`):
  - **Excepciones con ASan en Windows**: las pruebas de la consola y de VisualScriptRuntime se caian con ASan (access violation en `VCRUNTIME140.dll` o `0xC0000409`). No era de su codigo: con el modo por defecto de use-after-return (`runtime`), Clang reserva el marco de ASan de cada funcion con un `alloca` dinamico y ajusta `rsp` alrededor de cada llamada tambien dentro de los funclets de los `catch`, cuya informacion de unwind no lo describe; una excepcion que sale de un `catch` (`throw;`, lanzar otra o llamar a algo que lanza) desenrolla mal y `__CxxFrameHandler3` lee basura. El build con sanitizers en Windows va ahora con `-fsanitize-address-use-after-return=never` (`cmake/CramionSanitize.cmake`; no se pierde nada: en Windows la pila falsa ya estaba apagada por defecto). Prueba nueva en `CramionCoreTests` (`excepciones`: relanzar, lanzar otra y una llamada que lanza desde un `catch`).
  - **miniaudio 0.11.26** (antes 0.11.25): uso de memoria ya liberada en el gestor de recursos al fallar la carga de un sonido (`ma_resource_manager_data_buffer_node_acquire`), visto con ASan. La 0.11.26 lo corrige ("Resource Manager: Fixed a possible crash when loading fails") y trae otros arreglos de la libreria: ya no corta el final de los sonidos, sin saltos al suavizar el volumen, inicios programados bien y AAudio (Android) sin caidas al cambiar de salida. `THIRD_PARTY_NOTICES.md` al dia.
  - **Supresiones de UBSan con LF**: `cmake/*.supp` va con LF tambien en Windows (`.gitattributes`). Con CRLF (`core.autocrlf`), el lector de LLVM no acepta la linea en blanco ("failed to parse suppressions") y todas las pruebas con sanitizers se paraban al empezar.
  - **Corrutinas de C++ con UBSan**: en la promesa de `Task` (SDK, `Coroutine.h`) la base vacia `TaskResult<void>` va delante de `CoPromiseBase`. Detras, en el ABI de MSVC quedaba justo al final del objeto y UBSan daba por error cada `co_return` ("member call ... with insufficient space"). Solo cambia el orden de las bases dentro de la DLL de los scripts.
  - **Tiempos con sanitizers y con el PC cargado** (`CramionCore/tests/TestTiming.h`, nuevo): las comprobaciones de rendimiento de World Partition, navegacion y los mundos voxel (y sus `.inc`) toman la mejor de varias tandas donde hace falta y su limite se multiplica por 16 con sanitizers y por `CRAMION_TESTS_TIME_SCALE` si se pone (PC cargado); el tiempo maximo de cada prueba en CTest, por 8 con sanitizers. Los escenarios del perfilador (`CramionOptimizationTests`: estadisticas, captura de un tiron, carga y PC lento) miden cuanto para el sistema el hilo en cada frame simulado y repiten los intentos en los que lo paro; la comparacion de la cache de `CramionKeyframeTests` con la via lenta toma la mejor de varias tandas alternadas. `CramionFeatures21Tests` (hornea lightmaps con todos los hilos) tiene 300 s de tiempo maximo en CTest. Sin sanitizers, sin la variable y sin carga, los limites y las comprobaciones son los de siempre.
  - Objetivo `cramion_tests_rapidos` (solo las `rapidos` sin GPU): lo compila el preset `clang-asan`.
- **CI**: job **Android** (presets nuevos `android-arm64` y `android-armv7`: `libmain.so` y `libcramion_scripthost.so` de cada ABI con el NDK fijado, como los compila el editor), job **ASan + UBSan** (`cramion_tests_rapidos` y `ctest --preset rapidos-asan`) y **el manual al dia** en Windows: `cramion_docgen` + `gen_cpp_api.py` + `examples_cpp.py` sin diferencias en `docs-src` y `build_manual.py` sin diferencias en `docs/manual` (fuera de `main` solo avisa). Las comprobaciones de lo generado estan en `.github/scripts/comprobar-generados.sh` (`sdk`, `docs`, `manual`) y se pasan igual en local.
- **Manual**: la referencia de componentes de `docs-src` regenerada con `cramion_docgen` (le faltaban componentes y propiedades: Outline, UIEventTrigger, PartitionObject, las Rejillas y Data Layers del World Partition...). Lo que estaba escrito a mano en esas paginas (y se perdia al regenerarlas) pasa a `CramionCore/tools/DocGen.cpp` (introducciones de TerrainGrid, VfxGroup, WorldPartition, VoxelWorld y AudioSource) y la ayuda del modo de tonemapping, a su propiedad. `docs-src/build_manual.py` calcula el `?v=` de `manual.css` sin contar los finales de linea (con `core.autocrlf` salia otro y cambiaban todas las paginas). Pagina "Pruebas automaticas": las pruebas del propio motor y la CI.
- **Pruebas que ya fallaban** (ninguna era un fallo del motor; los mundos no cambian):
  - `CramionFeatures21Tests`: la densidad de las cartas del lightmap descuenta el redondeo de xatlas a texeles enteros (cartas pequenas: 1,27 y 1,34 por encima de 1,25) y la prueba de rebotes compara 3 rebotes con 1 (con solo un suelo y una pared, el 2.o rebote no vuelve a la pared: 0,651 frente a 0,652 era ruido).
  - `CramionVoxelTests`: las huellas del mundo con densidad 1 son las del mundo de hoy (cambiaron a proposito con ARBOLES-HZ, CIUDADES, NATURALEZA-HZ y RAMAS-HZ); las charcas con nenufares se buscan alrededor del sitio del pantano (en sus 5 x 5 chunks ya no hay) y el terreno lejano se compara en una columna con su superficie natural (el sitio del pantano cae en el suelo aplanado de una estructura y el del otono en una boca de las cuevas inmensas).
- `PRUEBAS.md`: CI nueva, como verla funcionar y como pasarla en local, limites de tiempo, supresiones con LF, donde va el texto de la referencia de componentes, la causa de las excepciones con ASan y lo que pasa con las excepciones en el build de fuzzing.

### Arreglos de fallos que ya estaban
- **Paquetes de la Store: nombre y versión en las rutas**: el instalador metía en las rutas de `Library/PackageCache` y `Assets/Packages` la versión que devuelve el servidor y el nombre de su catálogo sin validarlos; con `../`, un servidor malo (otro registro o uno comprometido) podía borrar y escribir fuera de la caché, por ejemplo dejar `.cpp` en `Assets/Scripts`, que se compilan solos. Ahora se validan con las mismas reglas que usa la API al subir (`validName` / `validVersion`).
- **Instalar un paquete y abrir otro proyecto**: una instalación que se estaba descargando (o esperaba a las importaciones) al abrir otro proyecto se aplicaba en el nuevo con lo preparado en la caché del anterior y podía guardar la lista de paquetes del anterior en el `Packages.json` del nuevo. Ahora no se instala y se avisa.
- **MCP `delete_file`**: `"."` o `"Assets/"` borraban la carpeta `Assets` entera (ahora es un error), y el UUID o el nombre solo se buscan si la ruta no existe (una carpeta `Texturas` podía confundirse con un `Texturas.png` de otro sitio y se borraba ese).
- **Juego exportado: carrera al cargar la escena**: medir o soltar la RAM de los modelos mientras el hilo de la pantalla de carga los lee podía cerrar el juego. Ahora se espera a que lea el último modelo (un aviso de memoria baja queda pendiente hasta entonces).
- **Archivos dañados**: un `.crpack`, `.datapack`, `.crdata` o cielo HDR estropeado ya no cierra el juego ni pide memoria sin fin (ver *CI y calidad*), y con miniaudio 0.11.26 ya no se corta el final de los sonidos.

### Cambios a tener en cuenta
- **Orden de los scripts de C++**: ahora es estable (prioridad de la clase y, a igual prioridad, orden de creación) y el mismo en el editor, el juego y el servidor dedicado; antes salía del orden de una tabla hash. `script.cpp.StableOrder = false` vuelve al de antes.
- **Macros de Visual Scripting y Blueprints**: Do Once, Gate, Do N, Flip Flop, MultiGate, los Break de los bucles y Retriggerable Delay dentro de una macro guardan su estado por llamada, no por objeto (como Unreal). `script.vs.MacroStatePerCall 0` vuelve a lo de antes.
- **Atajos del editor con modificadores exactos**: `W` solo es `W`; `Mayus+W`, `Ctrl+Mayus+Z`, `Mayus+Supr` y `Mayus+Z` ya no hacen lo mismo que sin `Mayus` (cambiar de herramienta, deshacer, borrar y cambiar el pivote). Se reasignan en *Editar > Preferencias > Atajos*.
- **Arrastrar en un sitio libre de la vista Escena** dibuja un recuadro y cambia la selección al soltar (antes no hacía nada). Se apaga en *Editar > Preferencias > Vista de Escena*.
- **Actualizador**: solo descarga por `https://` y ya no instala una versión que no publique su SHA-256 (las de GitHub lo publican). Si la versión trae firma Ed25519, tiene que valer; si un `.exe` o `.dll` del paquete trae una firma Authenticode rota, no se instala.
- **Paquetes de la Store con código C++**: su código nunca se compila sin permiso. El Package Manager enseña los archivos y quién lo publicó y pregunta; por MCP, `package_install` lo deja bloqueado salvo con `"allow_cpp": true`.
- **Juegos exportados (y servidor dedicado)**: al arrancar comprueban, solo por tamaño y fecha, la carpeta donde descomprimen sus assets y vuelven a sacar del paquete lo que falte o haya cambiado (`verify_assets=none` en `game.ini` lo apaga). Una carpeta descomprimida por una versión anterior se descomprime entera una vez.
- **Android**: `allowBackup` apagado por defecto, así que las partidas y los ajustes ya no van a la copia de seguridad de Google (casilla *Copia de seguridad de los datos* en la configuración de compilación). Con los avisos de memoria baja se sueltan modelos, texturas y sonidos sin usar, que se vuelven a leer si hacen falta (`memory.TrimOnPressure 0` lo apaga; `memory.TrimCallbacks 0` vuelve a mirar los avisos cada 2 s). Con la calidad inicial *Baja* (la de por defecto en *Perfil móvil*) ya no hay sombras del sol y la iluminación es la ligera; vuelven con *Media* o más. *Baja* y *Media* escalan con FSR 1 (67 % y 75 %) en vez de TAA, y lo que depende del equipo en el `Graphics.ini` del proyecto vuelve a automático en el móvil.
- **Banner del arranque de los juegos exportados**: es el nuevo «Game powered by Cramion» sobre negro y llena la ventana en lugar de ajustarse a ella; fuera de 16:9 se recorta un poco por los lados o por arriba y abajo (el 60 % del centro siempre se ve).
- **Mundos de bloques** (generador Aventura): con la misma semilla, lo que se genera ahora no es lo de la 2.7.1 (océanos, naturaleza, ciudades y entradas de cueva; `cave_entrances = 0` quita las entradas), y se ven distintos: relieve teselado de cerca (en PC), hojas esponjosas, menas en relieve y luces reales de los bloques, encendidos por defecto (`voxel.tess.Enabled`, `voxel.mesh.FluffyLeaves`, `voxel.mesh.OreRelief`, `voxel.lights.Enabled`). Los chunks ya guardados no cambian; los que se guardan con la 3.0 llevan ids de 16 bits, que una versión anterior del motor no lee bien.
- **Mandos HID genéricos en Windows**, encendidos por defecto: los mandos USB baratos y los 8BitDo o Logitech en modo D ya funcionan. Si un volante o una palanca da ejes descentrados, `CRAMION_GAMEPAD_HID_GENERIC=0` los apaga.
- **Lightmaps**: el atlas se sube sin esperar, así que al abrir una escena o volver a hornear pueden faltar uno o dos frames de lightmaps. `CRAMION_LIGHTMAP_SYNC=1` vuelve a la subida con espera y `CRAMION_REPLACE_WAIT_IDLE=1` a los `vkDeviceWaitIdle` de antes.
- **Formas de mezcla**: se importan y se dibujan en la GPU por defecto (`asset.import.BlendShapes` y `render.BlendShapes`). Las de un FBX leído con assimp empiezan con peso 0 (la cara neutra). Un modelo importado con una versión anterior no trae sus formas hasta reimportarlo.
- **DLSS** recibe la máscara reactiva (`render.DlssReactiveMask`, encendida): menos estela en partículas, transparentes y reflejos nítidos.
- **Audio**: la lluvia, el viento y los truenos van por el bus *Ambiente*. Con miniaudio 0.11.26 ya no se corta el final de los sonidos.
- **Shader Graph**: el nodo *Voronoi* usa la función común, así que un grafo guardado con una versión anterior cambia de dibujo (otras celdas) la próxima vez que se guarda. Un `.crshader` propio que defina `voronoi(vec2, float)` o `voronoi(vec3, float)` deja de compilar por la sobrecarga nueva.
- **SDK de C++**: `cramion::Terrain` y `cramion::Tween` son espacios de nombres nuevos; un script con un tipo propio con uno de esos nombres y `using namespace cramion;` da una ambigüedad al compilar.
- **Formatos**: un `.crterrain` con agujeros se guarda en la versión 2, que una versión anterior del motor no abre (sin agujeros se sigue guardando la 1 de siempre). Los `.crrefl` se guardan comprimidos (versión 2; los de antes se siguen leyendo). Las `.obj.cramcache` de las escenas de demostración se rehacen una vez.
- **Red**: el Welcome de un servidor 3.0 lleva 4 bytes más (las capacidades). Un cliente 2.7 sigue entrando (el servidor espera su respuesta 2 s), pero no recibe RPC. La replicación por deltas (protocolo 3) solo va si el servidor y los clientes la encienden.
- **MCP**: `delete_file` ya no borra un asset que otros usan, salvo con `force`.

### Falta probar en GPU, en el editor y en el móvil
Todo lo de arriba compila y pasa sus pruebas de consola (sin GPU ni ventanas), pero no se ha visto en pantalla. Queda por mirar:
- **Render**: capas de render en todo lo que se dibuja, sombras por capas (también por rayos), arma en primera persona con sombra y en VR, contornos de juego; salida HDR10/scRGB en una pantalla HDR; Reflex y Anti-Lag 2 en NVIDIA y AMD; sondas con caja (modo compatible, vidrio y agua, gizmo); GTAO; formas de mezcla (caras, vectores de movimiento, sombras y rayos); niebla, froxels, orden común y OIT en lo transparente; color de vértice, `INSTANCE_DATA` en `vertex()` y su sombra, y los nombres en RenderDoc; agujeros, faldones y sombras del terreno, triplanar y mezcla por altura; lightmaps sin esperas y los cambios de resolución, sombras locales y filtrado en pleno juego. Todo con la capa de validación de Vulkan.
- **Interfaz del juego**: el camino nuevo del render (giro y escala, máscaras con forma, relleno, texto con iconos y enlaces) y la navegación con mando en un juego de verdad.
- **Editor**: recuadro, ajuste a vértice y a superficie, *Bajar al suelo*, Consola, filtro de la Jerarquía, disposiciones, escala y atajos; el Inspector de los prefabs (cambios de estructura, iconos, cambiar la base); la ventana Animator (capas en vivo, `.crmask`) y el editor de curvas; el Mezclador de audio; el gizmo y las asas de las juntas; la ventana Navegación (hornear, áreas, tipos de agente) y los gizmos de los enlaces; *Jugar en red* con 2 y 4 jugadores; el Package Manager con un paquete con código C++; *Buscar referencias*, el borrado seguro y *Exportar solo lo usado*; el orden de ejecución y el tiempo del juego en la Configuración del motor.
- **Banner del arranque**: en ventana, maximizado y en pantallas 16:10, 4:3 y 21:9.
- **Android**: memoria (`onTrimMemory` también en segundo plano), informes de cierre con el permiso del jugador, texturas ASTC/ETC2 de las imágenes sueltas y de las capas del terreno, vibración del mando, `allowBackup`, y en el modo compatible las sondas, el GTAO ligero, el biplanar del terreno y las formas de mezcla por la CPU.
- **Red**: un juego con `net.Replication 1` (deltas, presupuesto, interés), RPC con y sin permiso, el servidor dedicado con `--crash-test`, y un cliente 3.0 contra un servidor propio que hable el protocolo 2.
- **Linux**: nada de la 3.0 se ha compilado en Linux (informes de cierre del servidor por señales, *Jugar en red*, los mandos de `WindowX11.cpp`) y la CI de GitHub aún no ha hecho su primera pasada.
- **FFmpeg** (`CRAMION_WITH_FFMPEG`): sus DLL junto al editor y al juego, las `.so` en el APK y la política de `rtsp://` sin probar con un FFmpeg real.
- **Actualizador**: una versión firmada de verdad (el `.sig` publicado con el zip). El motor sigue saliendo sin firma Authenticode (falta un certificado de firma de código).
- **Conocido**: *Bajar al suelo* usa la altura del terreno sin mirar sus agujeros.

### Integración
- Rama `v3-integra`, desde `main` (que ya traía la tanda de la 2.8.0: `rm-scripts`, `rm-audiofis`, `rm-anim`, `rm-capas`, `rm-salida`, `rm-luz`, `rm-ci`, `rm-ufbx`, `rm-prefabs` y `rm-android`, fusionadas en `rm-integra`). Las 20 ramas de la 3.0 entraron en dos rondas: `v3-base`, `rm2-morph`, `rm2-editor`, `v3-terreno` y `v3-editorux`; después `rm2-ci`, `rm2-scripts`, `rm2-luz`, `rm2-capas`, `rm2-salida`, `rm2-audiofis`, `rm2-android`, `v3-transparentes`, `v3-material`, `v3-seguridad`, `v3-restos`, `v3-nav`, `v3-ui`, `v3-red` y `v3-assets`. En los conflictos se quedaron las dos partes, y las páginas generadas del manual se regeneraron con `cramion_docgen` y `gen_cpp_api.py` en vez de resolverlas a mano.
- Arreglos de la integración: el orden común de los transparentes y el OIT respetan la *Culling Mask* (sprites y partículas pasan por `visibleSprites` / `visibleParticles`, como sus pases de siempre); F1 abre el manual con el atajo configurable y el dominio nuevo; `TerrainPass::reloadLayerFile` usa la clave de las capas con sus mapas de altura (no compilaba); en `ShaderTests.cpp` la variable `far` (una macro de `windows.h`) pasa a llamarse `distant`.
- `Api.gen.h` regenerado con `cramion_sdkgen` (737 funciones, 8 propiedades y 208 de entidad), la referencia de componentes y la de C++ regeneradas, y `docs/manual` con 156 páginas (19 nuevas).
- Pruebas: `ctest -L rapidos` 74/74; `CramionCppScriptTests` 116/0; `CramionVoxelTests` 307/0 con `CRAMION_TESTS_TIME_SCALE=4` (sin la variable, 2 fallos de tiempo en «los chunks de una plaza hostil se generan rápido»: unos 5 ms de media con un tope de 4 ms, también sin otras compilaciones en marcha y con la 2.8.0 de `main`); `CramionAndroidBuildTests` 59/0; `CramionTemplateTests` 121/0 (13 de las 14 plantillas: la *online* no se pasó por el cortafuegos); `web-api/test_api.py` bien.
- CTest registra tambien las pruebas nuevas de la 2.8.0: `CramionCoroutineTests`, `CramionRenderLayersTests`, `CramionOutputTests`, `CramionReflectionProbeTests`, `CramionFbxTests`, `CramionMobileTextureTests` y `CramionRamCrashTests` (las de `tests/native`, como `CramionApiAnimApiTests` y `CramionApiDebugApiTests`, entran solas).
- `cramion_asset_tool` enlaza otra vez: `Importer.cpp` registra ahora CVars (`asset.fbx.Loader`, `asset.import.BlendShapes`) y la herramienta, que no usa CramionCore, lleva su propio `CVar.cpp`.
- CTest registra también las pruebas nuevas de la 3.0: `CramionTransparentTests`, `CramionAssetGraphTests`, `CramionBannerTests`, `CramionPackageCodeTests`, `CramionEditorUxTests`, `CramionServerCrashTests` y `CramionMultiPlayTests`.

## 2.7.1

Animación por claves como en Blender y un repaso a fondo del trazado de rayos (por qué se veía peor que el raster), de la luz volumétrica y del coste de la escena de rayos.

### Grabar sin robar el foco (modo cine y arranque)
- **Modo cine (`cinema` por MCP) sin activar la ventana**: al entrar ya no llama a `SetWindowPos(HWND_TOP)` ni `ShowWindow(SW_RESTORE)`, y al salir ya no maximiza con `ShowWindow(SW_MAXIMIZE)`. Ahora cambia el tamano con `SWP_NOACTIVATE | SWP_NOZORDER` (restaura con `SetWindowPlacement` + `SW_SHOWNOACTIVATE`) y al salir ocupa el area de trabajo, tambien sin activar. Se puede grabar un trailer con otro programa delante: la ventana tapada sigue dibujando (en modo cine y en Play no hay limite de segundo plano) y `screenshot` captura con `PrintWindow`.
- **En Play, el modo cine graba la vista de Juego** (la camara del juego, sin ayudas del editor; `EditorApp::cinemaSlot()`). Fuera de Play sigue grabando la vista de Escena y `cinema_step` puede mover su camara.
- **`CRAMION_NO_ACTIVATE=1`** (variable de entorno): el editor abre su ventana detras de las demas y sin activarse (`SetWindowPos(HWND_BOTTOM, SWP_NOACTIVATE | SWP_SHOWWINDOW)`, del tamano del area de trabajo en lugar de maximizada). Sirve para trabajar por MCP mientras el usuario usa otro programa delante. El editor nunca llama a `SetForegroundWindow` ni a `SetFocus`.

### Cambio de escena sin barra del motor (carga asíncrona como Unity)
- **Fuera la barra de progreso del motor** al cambiar de escena en el juego compilado (CramionPlayer): la pantalla negra con el título, la barra azul y "Cargando modelos (n/m)" que salía con `Scene.load`, y la línea de progreso bajo el banner de arranque. Ahora el motor no dibuja nada encima del juego; con `Scene.load` se ve el último frame hasta que la escena nueva está lista. Se puede volver a poner en la configuración de compilación (**Mostrar progreso de carga del motor**, `show_engine_loading`, apagado por defecto).
- **`Scene.loadAsync(nombre, "single" | "additive", notificar)`** (como `SceneManager.LoadSceneAsync`; `ecs/SceneLoading.h`): la escena actual sigue jugando y dibujándose mientras el `.crscene` se lee y se parsea en un hilo de IO, sus modelos (mallas, texturas decodificadas, LODs) se leen en los hilos del AssetManager y sus entidades se crean **ocultas** por tandas (`scene.LoadBudgetMs`, 4 ms por frame). Progreso 0–0.9 cargando, 0.9 lista, 1 activada; `Scene.allowActivation(id, false)` la deja en 0.9 hasta permitirlo. Al activarse en modo *single*, en un frame: se paran los sistemas de la escena (física, audio, video, terreno, World Partition, navegación, bloques), se destruyen sus objetos con `onDestroy` salvo los persistentes, se activan los nuevos y los sistemas arrancan con ellos. **Los scripts no se reinician**: lo persistente sigue con su estado. *Additive* suma la escena; `Scene.unloadAsync(nombre)` la quita. Además `Scene.loadProgress`, `Scene.loadIsDone`, `Scene.loadedScenes`.
- **DontDestroyOnLoad**: `Entity:dontDestroyOnLoad()` / `isDontDestroyOnLoad()` y `Scene.dontDestroyOnLoad(entidad)` (cuenta la raíz). Con `loadAsync` sobreviven con su estado; con `Scene.load` pasan a la escena nueva con sus UUID (sus scripts empiezan otra vez). Si la escena nueva trae un objeto con el mismo UUID que uno persistente, no se duplica.
- **Mensajes a los scripts**: `OnSceneLoadProgress` {id, scene, progress} al objeto `notificar`; `OnSceneActivated`, `OnSceneUnloaded` y `OnSceneLoadFailed` {id, scene, mode} a todos los objetos con scripts (C++ con `on(...)`, Visual Scripts como Custom Event).
- **SDK de C++**: `AsyncOperation op = Scene::loadAsync("Nivel2", LoadSceneMode::Additive);` con `progress()`, `isDone()`, `allowActivation(bool)`; `Scene::unloadAsync`; `entity().dontDestroyOnLoad()`. Funciona igual en Play del editor (al parar vuelve la escena del editor) y en el servidor dedicado.
- Recargar la misma escena con `loadAsync` (o una copia con los mismos UUID) no choca: las entidades nuevas llevan UUID nuevos y sus referencias internas se remapean. Pruebas: `CramionSceneLoadTests` y `CoreApiTests` (Scene.loadAsync).

### Color del cielo
- **`Sky` con colores propios** (grupo *Color del cielo*; manual: *Ambiente > Color del cielo*): `color_mode` *Fisico* (por defecto, el cielo de siempre), *Degradado* (`zenith_color`, `horizon_color`, `ground_color` y `gradient_curve`) o *Degradado por paradas* (`gradient`: hasta 8 colores por altura en grados). Con `time_colors` los colores de día se mezclan con los del atardecer (`sunset_*_color`) y de la noche (`night_*_color`) según la altura del sol. Además `sky_intensity`, `color_blend` (mezcla con el físico), `sun_halo` y `sun_tint` (tinte del disco solar y su halo, también en el cielo físico).
- El color se aplica en la LUT del cielo (`sky_lut.frag`, `GpuSkyPush` de 128 bytes con los colores en media precisión), así que el fondo, la **niebla**, los **reflejos**, la **luz ambiente (IBL)** y la luz de las nubes lo toman a la vez; `lighting.frag` pinta bajo el horizonte el color del suelo del degradado y tiñe el disco solar (`GpuLights::sky_tint`). La LUT y el IBL se rehacen solo cuando cambia el color.
- API de scripts nueva `Sky.*` (C++ y Lua): `setColorMode`, `getColorMode`, `setColors`, `getColors`, `setSunsetColors`, `setNightColors`, `setTimeColors`, `setGradient`, `setCurve`, `setIntensity`, `setBlend`, `setSunTint`, `setSunHalo`. Todos los campos se pueden cambiar también con `set_component` (MCP) y `setField("Sky", ...)`.
- Las escenas y prefabs de antes cargan igual (sin los campos nuevos quedan en *Fisico*).

### Animación por claves (como Blender)
- **Componente `KeyframeAnimation`** y ventana **Animación** (Dope Sheet y Gráficas). Rombos en el Inspector, `I` / `Alt+I` en la Escena y grabación automática al soltar el gizmo.
- **Curvas Bézier como las F-Curves**: asas automáticas (con y sin límite), vector, alineadas y libres; interpolación constante, lineal o Bézier; extrapolación constante, lineal o en ciclo. Se anima cualquier campo float, int, bool, enum, Vec2 o Vec3 que describa `reflect()`, de la propia entidad o de otra.
- Suena en Play y en CramionPlayer (una vez, en bucle o ida y vuelta, con velocidad). Pruebas: `CramionKeyframeTests`.
- Al aplicar las curvas, `reflect()` ya no recorre los campos ocultos (un `EditableMesh` animado se serializaba entero en cada frame).

### Trazado de rayos: lo que se veía mal
- **Ruido de los rayos** (`sampleNoise`, `rt_common.glsl`): las dos dimensiones salían del mismo ruido desplazado (`y = fract(x + c)`), así que todos los rayos de la GI salían por una sola espiral del hemisferio y los de un píxel eran el mismo valor desplazado: manchas que nadaban y una GI que no convergía. Ahora cada dimensión tiene su patrón y cada rayo su índice en R2.
- **Sin SSAO encima de la GI por rayos**: la GI por rayos ya trae la oclusión del mundo y el SSAO la oscurecía otra vez (esquinas e interiores sucios). Con GI por rayos el SSAO no se calcula (`rayTracedGiActive()`); la AO horneada del material sigue.
- **Las sombras por rayos sustituyen a los mapas** (sol, puntuales y focos) cuando todo lo que proyecta sombra está en la escena de rayos (`rt_shadow_casters_complete_`, bit 4 de `lights.rt_shadows.x`): sin PCSS ni sombras de contacto encima, así que sin penumbras dobles, acné ni sombras despegadas. Si falta algún actor (personaje sin hueco), el mínimo de los dos de siempre. Casi de canto a la luz sigue mandando el mapa.
- **Personajes animados en la escena de rayos**: su piel se calcula en la GPU (`rt_skin.comp`, la misma cuenta que `skinned.vert`) y cada uno tiene su BLAS, reajustada cada frame y rehecha cada 30; hasta 32 a la vez, los más cercanos. Salen en los reflejos (también fuera de pantalla), en la GI y en las sombras por rayos. Máscara `kMaskCharacter` e indicador `ActorDraw::in_tlas`.
- **Reflejos**: la historia se reproyecta también con el punto virtual reflejado (lo pulido ya no resbala ni pierde la historia al andar), con una distancia al impacto filtrada (mediana 3x3) y con el vector de movimiento del G-buffer. El filtro espacial pasa a 4 pasadas con un radio que sale del lóbulo de la rugosidad, la distancia al impacto y la historia, con la varianza prefiltrada. Las muestras GGX bajo el horizonte se repiten en vez de caer al espejo.
- **Sombras**: la historia se recorta a la media ± desviación de un 5x5 (antes el mín/máx de un 3x3: la penumbra parpadeaba), descarta lo destapado comparando la profundidad guardada y sigue a lo que se mueve con el vector de movimiento. Filtro espacial nuevo (`rt_shadow_spatial.comp`) con el radio de la penumbra, que sale de la distancia al bloqueador que ahora guarda `rt_shadows.comp`: las sombras de contacto quedan nítidas. Las luces de cada píxel se eligen con la normal real (sin manchas por el normal map).
- **Reproyección temporal con jitter**: los filtros temporales de las sombras, los reflejos y la GI reproyectaban con la vista-proyección anterior sin jitter sobre historias dibujadas con él (hasta medio píxel desplazado: emborronado y temblor con TAA, FSR o DLSS).
- **Tope de la GI por rayo** de 4 a 16: lámparas y emisivos apenas iluminaban.
- **Máscara reactiva de los reflejos nítidos**: `lighting.frag` marca en el alfa cuánto pesa en el píxel la luz reflejada de lo poco rugoso (hasta 0,5). El TAA y FSR 3 dan más peso al frame nuevo ahí: sin estela en suelos pulidos y agua.
- **Path tracing**: la niebla ya no se divide por π dos veces (salía ~3 veces más oscura) y las superficies con lightmap no suman la luz horneada como emisión (se contaba dos veces).
- **Editar un material** actualiza también su copia para los rayos (color, metal/rugosidad, emisión, tiling); si cambia el recorte por alfa, la escena se rehace.

### Trazado de rayos: coste
- **TLAS persistente**: instancias estáticas (árboles, que solo se envían al volver a elegirlos) y dinámicas detrás; solo se escribe lo que cambia y, si solo hay movimiento, se reajusta (MODE_UPDATE) en vez de reconstruirse (entera cada 90 reajustes o si cambia el número). Instancias en la VRAM visible desde la CPU (ReBAR).
- **BLAS**: por tandas en una sola llamada (scratch de 64 MB por tanda); las del streaming se compactan unos frames después sin esperar a la GPU; tope de 300 000 triángulos por frame (antes 1,5 M); el terreno esculpido se reajusta (rehecho cada 16) con un staging persistente. Toda la memoria del trazado pasa por VMA.
- **GI por rayos apagada sin coste**: los rayos de la GI y el CacheResolve solo corren con la GI o con los reflejos por rayos (su caché de radiancia). Con solo las sombras por rayos eran 1-3 ms para nada.

### Mundo de bloques
- **Generador Aventura** (`VoxelWorld.generator`, `GeneratorAdventure.cpp`): continentes grandes, montañas afiladas, acantilados de piedra en las pendientes, ríos con su valle (el cauce baja del nivel del mar y el océano los llena), mesetas de terracota por capas en el desierto, nieve en las cumbres, playas con palmeras, bosques con robles de copa redonda (algunos gigantes), abedules y abetos, cactus con brazos, vegetación densa (campos de flores, helechos, arbustos, setas, juncos en las orillas, musgo) y cuevas anchas con entradas en las colinas, musgo, setas y setas luminosas (dan luz); bajo el nivel del mar, inundadas. Determinista por semilla; ~0,6 ms por chunk. El mundo guardado recuerda su generador.
- **Estructuras** (`Structures.cpp`, `StructureBuild.cpp`; manual: *Estructuras del mundo de bloques*): el generador Aventura planifica regiones de 384 m por semilla y estampa cada estructura en los chunks que toca al generarlos (sin tirones, igual en cualquier orden de carga). En el origen, siempre la capital **Aurelia** (murallas con torres y tres puertas, castillo con salón del trono, biblioteca, armería, comedor, dormitorio real y calabozos, plaza con fuente y mercado, taberna, herrería, templo, tiendas, establo, más de cien casas amuebladas y muelle si hay costa). Además aldeas (de prado, nieve, desierto y playa), ciudades amuralladas, torres de mago, ruinas, portales y mazmorras de 2-3 pisos (salones, bibliotecas, criptas, calabozos, puentes sobre lava, salas inundadas, trampas, tesoro y sala del jefe). Terreno aplanado con rampas y sin árboles dentro; todos los edificios amueblados por dentro. API: `Voxel.structuresNear(pos, radio)` y `Voxel.structureAt(pos)` con sus puntos (aldeanos, mercaderes, cofres, jefe, spawners, entrada, portal, inicio...). 63 bloques nuevos de construcción, muebles y mazmorra (tejas de colores, entramado, faroles y braseros que dan luz, mesas, camas, estanterías...). Pruebas en `CramionVoxelTests`.
- **13 bloques nuevos**: helecho, arbusto, aciano, lavanda, margarita, seta roja, seta parda, seta luminosa, juncos, hierba seca, musgo, arena roja y terracota.
- **Color liso** (`VoxelWorld.flat_colors`): cada bloque de su color medio, sin relieve, con una variación suave de tono por bloque (`voxel.frag`); las plantas y las menas conservan su dibujo y las hojas son macizas.
- **El mar de los mundos de bloques** (`water::voxelSeaPreset`, la plantilla lo usa): olas de 0,15 m sin rompientes y agua menos transparente. Con el de océano el agua subía por las playas, la espuma de la orilla dibujaba manchas blancas siguiendo los escalones del fondo y se veía todo el interior.
- **Sombras de los bloques con trazado de rayos**: los vóxeles (y la vegetación lejana) no están en la escena de rayos, así que con ellos las sombras por rayos ya no sustituyen a los mapas (se perdían las sombras de las hojas y del terreno).
- **Lluvia a cubierto en los mundos de bloques**: el mapa de lluvia sigue a la cámara (192 m), dibuja los bloques y se rehace al alejarse o al cambiar bloques. Antes no había mapa (no hay actores) y llovía bajo los árboles, en las cuevas y en las casas.
- **Densidad de árboles y claros** (`VoxelWorld.tree_density`, 0..2, y `VoxelWorld.clearings`, 0..1; generadores Clásico y Aventura): por debajo de 1 los bosques quedan en manchas grandes (ruido de ~200 m) con praderas abiertas entre ellas; `clearings` abre claros redondos de 30-60 m dentro de los bosques; con cualquiera de los dos, franja sin árboles (hasta 16 m) alrededor de aldeas, ciudades y sus caminos. Determinista por semilla; con los valores por defecto (1 y 0) el mundo sale idéntico al de antes (huella comprobada en `CramionVoxelTests`). Inspector, escenas, `set_component` y `world.json` (cada mundo guardado recuerda sus valores). Más espacio para combatir: p. ej. 0,45 y 0,5.
- **`waterLevel(x, z)`** (generador Aventura) compara con la altura final del terreno (tras el aplanado de aldeas y ciudades): donde una aldea dejó el suelo por encima del mar devolvía 62 (p. ej. en el origen) y ahora 0.

### Luz volumétrica
- **Linternas y faroles en la niebla**: cada luz local se integra solo en el tramo del rayo que cae en su alcance, con muestras cada metro como mucho. Antes se miraba en el punto del paso grande y se multiplicaba por todo el paso: hasta lo lejano (8 pasos y unos árboles a 200 m: 25 m por paso), la muestra que caía junto a la linterna contaba como 25 m de aire iluminado y el fondo se llenaba de puntos y niebla gris o blanca. El velo que queda delante de una linterna es la luz que rebota de verdad en la niebla.

### Rendimiento
- **Claves en Play unas 4 veces más rápidas**: cada curva resuelve una sola vez a qué campo escribe (desplazamiento, tipo y límites) y escribe directamente en el componente, sin texto ni búsquedas por frame (500 animaciones de 4 canales: 127 µs por frame frente a 521). Lo que vive en listas sigue por la vía lenta. El sistema olvida las entidades destruidas.
- **Animar la posición ya no pisa el giro** que dejan la física o los scripts (antes `Transform::onChanged` lo rehacía desde los grados).
- **Poses de los personajes en paralelo** (`jobs::parallelFor`, CVar `anim.ParallelPoses`, activo por defecto): la máquina de estados va en serie, las poses en varios hilos y la IK, el ragdoll y los phys bones otra vez en serie y en orden. Menos reservas de memoria por personaje, los componentes del esqueleto en caché (`cachedRig`) y el Animator reutiliza la pose de reposo ya descompuesta. Zonas nuevas del perfilador: «Poses de animacion» y «Esqueletos y actores».
- **Un solo recorrido de la jerarquía activa** (`RenderSync::activeOrder`), guardado mientras el mundo no cambia: luces, cámaras, agua y actores lo reutilizan (antes, cinco recorridos completos por frame).
- **Vegetación**: una firma barata de lo que afecta a los bosques; si no cambió, no se rehace la lista de bosques ni el cruce con los terrenos.
- **Buscar un componente por nombre** usa una tabla hash (antes, comparar texto con los ~118 tipos).
- **Sombras de las luces puntuales**: con algo animado al alcance solo se redibujan las caras del cubo que toca (y una vez más las que tocaba), no las seis.
- **Buffers que la CPU escribe y la GPU lee** (uniformes, clústeres, huesos, instancias; sin uso de transferencia y hasta 32 MB) prefieren la VRAM visible desde la CPU (ReBAR/BAR) en vez de la RAM del sistema.

### Herramientas
- `cramion_render_bench`: `--flashlight`, `--flashlight-range <m>`, `--fog-density <1/m>` y `--volumetric-steps <8-32>` (la linterna en la niebla).
- `CramionCoreTests` vuelve a enlazar (le faltaba `Keyframes.cpp`).

### Cambios a tener en cuenta
- **Con GI por rayos no hay SSAO** (la oclusión ya viene en la GI). Sin rayos, igual que antes.
- **Sombras por rayos con todos los actores en la escena de rayos**: los mapas de sombras ya no oscurecen lo que los rayos ven iluminado. La vista de cascadas del editor sigue mostrando los mapas.
- **Alfa de la imagen HDR**: además de los transparentes, ahora lleva la máscara de los reflejos nítidos.
- **Personajes en la escena de rayos**: cada uno ocupa su BLAS y una copia de sus vértices en la GPU (hasta 32).

## 2.6.3

Efectos nítidos y que no desaparecen en combate: respuesta a la petición de Keryan del 21-10-2026 (VFX, imagen y nitidez), apartados 1 a 5.

### Nitidez de los efectos con TAA y escalado (apartado 1)
- **Jitter del TAA en todo lo que se dibuja encima** (`VulkanRendererVfx.cpp`, `VulkanRendererSprites.cpp`, `recordParticlePass`, `recordPrecipitationPass`): el VFX Graph, las partículas, la lluvia y los sprites se dibujan con la misma proyección con jitter que lo opaco y su profundidad (`jittered_projection_`, `current_jittered_view_projection_`). Antes iban sin él y la historia los emborronaba (~1 px interno, ~1,7 px de salida al 58 %), mientras las mallas `.crshader` transparentes salían nítidas. Las matrices sin jitter siguen para el culling, las luces y los vectores de movimiento.
- **Máscara reactiva**: los transparentes (VFX Graph, partículas, sprites, lluvia y `.crshader` transparentes) acumulan su opacidad en el alfa de la imagen HDR, que en la vista principal empieza a 0 (`lighting.frag` y el path tracing ya no escriben ahí la distancia; las capturas de la sonda sí). Los efectos aditivos marcan cuánto aportan. Sin attachments ni pases nuevos para el TAA del motor: `taa.frag` lee la máscara (dilatada 1 px con los vecinos que ya leía), sube el peso del frame nuevo hacia `render.taa.ReactiveWeight` y estrecha el recorte (de 1,25σ a 0,75σ) donde la hay. Sin estela en proyectiles, chispas y humo.
- **FSR 3 recibe la máscara** como `reactive` y `transparencyAndComposition` (`upscaler_reactive.frag`: un R8 a la resolución interna, solo con FSR 3; `UpscaleDispatch::reactive`).
- **CVars del TAA**: `render.taa.FrameWeight` (0,12, el peso de antes), `render.taa.ReactiveWeight` (0,5) y `render.taa.ReactiveStrength` (1; 0 apaga la máscara en el TAA y en FSR 3).
- **Samplers de VFX y Decals** con anisotropía y el sesgo de mips de la compensación del escalado (`upscaleMipBias`), como los modelos y el terreno. Antes, al 58 %, un mip más bajo y sin anisotropía. Se rehacen al cambiar la calidad (`VfxPass::setTextureFiltering`, `applyTextureFiltering`).
- **Halos aditivos** (`vfx.frag`, E6): en la mezcla premultiplicada, alfa 0 con color ya no se descarta ni sale negro (salvo con recorte de alfa propio).

### Las habilidades ya no desaparecen en combate (apartado 2)
- **Los efectos terminados no cuentan** (`VfxSystem::planFrame`, E21): un VisualEffect que no emite, sin eventos ni ráfagas pendientes y sin partículas vivas (lectura de la GPU, o pasada la vida máxima del bloque Lifetime, con al menos 0,25 s sin nacer nada) sale del presupuesto y deja de simularse (suelta su ranura de la GPU). `playEffect()`, un evento o un ciclo nuevo lo vuelven a empezar. Antes contaba hasta borrar la entidad: tres habilidades de 20-50 efectos llenaban el tope de Combate y, con DontCreate, las siguientes no salían.
- **Presupuesto por grupo** (E5; componente nuevo `VfxGroup`; sin él, la raíz del prefab con `vfx.groupPrefabs`, solo Héroe, Combate e Impacto): un grupo ocupa una instancia del tipo más importante de sus efectos y se crea o se quita entero. Una habilidad de 23 emisores ya no llena el tope de Baja ni sale a trozos. `playAt` con DontCreate cuenta grupos.
- **Efectos del jugador local** (`local_player` en el VisualEffect o en el VfxGroup, `entity().setEffectLocalPlayer(true)`): nunca se descartan, ni por distancia ni por tope; usan los límites de Héroe y entran los primeros. `priority` (`setEffectPriority(n)`, -100..100) ordena el resto: con el tope lleno salen antes los de otros jugadores y los de ambiente.
- **`Physics.raycast` / `sphereCast` / `overlapSphere` con `triggers`** (argumento tras `ignorar`: `true` los toca, `false` no, `nil` = Project Settings > Physics); en el SDK de C++, `Physics::QueryTriggers`. Las esferas trigger de los efectos desviaban la puntería.

### Topes de los efectos (apartado 3)
- **Ranuras de textura del VFX Graph que se sueltan** (E17): hasta 256 (antes 64; según `maxPerStageResources` del dispositivo). Sin sitio se suelta la que lleva más tiempo sin usarse (nunca una del frame en curso ni del anterior); al salir de Play o cambiar de escena se sueltan las que nadie usa. La imagen vieja vive hasta que la GPU acaba (`retireAfterGpu`, sin esperas). Si de verdad no caben, aviso en la consola («[VFX] AVISO: …») y en el editor del efecto.
- **Mallas de partículas sin el tope de 16** (E12): 128 ranuras y un pool de vértices e índices que crece ×2 sin `waitIdle` (hasta 2 M vértices). El tope cuenta las mallas vivas, no las cargadas en la sesión: las que ningún efecto usa se sueltan y su sitio se reutiliza tras los frames en vuelo. Aviso en la consola y en el editor del efecto.

### Fallos de dibujo de efectos (apartado 4)
- **Partícula de malla con su material** (E10): una salida Malla sin `.crmat` usa el color y la textura base de su modelo, con su UV. Antes usaba la textura de la salida y las hojas y astillas no se veían. «Textura de la salida en la malla» (`mesh_output_texture`) vuelve a lo de antes.
- **Hierba, decals y efectos a ras de suelo** (E16): los decals tiñen la hierba (cada brizna toma el decal de su raíz) y `VisualEffect.grass_radius` («Apartar hierba») aparta la hierba sin física, con los interactores de siempre.
- **Fundido suave en lo opaco** (E20): `MeshRenderer.smooth_fade` («Fundido suave», o `setMaterialParam("smoothFade", true)`): con opacidad < 1 el objeto se dibuja mezclado en la pasada de los transparentes, sin el ajedrezado del tramado. Por defecto, como antes.
- **Una cinta por proyectil** (E4): «Atributos de cinta» tiene «Id del evento» (una cinta por valor del evento, hasta 256 por efecto) y los bloques «Emitir…» tienen «Valor = id de la partícula». Antes el id salía de `gl_GlobalInvocationID.x % tiras`.
- **Colisiones sin la vista** (E3): «Colisión con la escena» tiene «Suelo sin la vista» (el terreno bajo el emisor hace de suelo aunque quede fuera de pantalla; `EmitOnCollision` y `TriggerOnCollide` se disparan igual). «Colisión con plano» tiene «En el mundo» y «Sobre el terreno».
- **KillBox** (E7): documentado que va en el espacio del emisor; opción nueva «En el mundo».

### Herramientas de efectos (apartado 5)
- **Recarga en caliente de `.crvfx`** (E1), y del `.crmat` de una salida Malla: los efectos que lo usan empiezan de nuevo con el del disco; el abierto en su editor también, si no tiene cambios sin guardar.
- **Texturas de efectos y de decals cambiadas con la misma ruta** (E2): se releen en su misma ranura o capa del atlas (recarga en caliente y al volver a pedirlas tras reabrir el proyecto). Ya no hace falta renombrarlas.
- **`.crmat`: número suelto en `shader_values`** (E19): `"brillo": 0.5` vale como `[0.5]`; lo que no es número ni lista se ignora con un aviso `[Material]` que nombra el archivo y la propiedad.
- **`.crshader`: 16 propiedades de números** (E11, antes 8) y error claro al pasarse. Antes la compilación síncrona compilaba el shader que no se había podido leer y el error de glslang tapaba el mensaje. Los juegos exportados con `.crshader` precompilados hay que volver a exportarlos.
- **Scripts de C++ sin parar el editor** (E14): Play con scripts por compilar compila en segundo plano («Compilando… N s») y entra solo al terminar; Stop lo cancela.
- **MCP asíncrono** (E9/E15): `cpp_compile` responde al momento con `{status:"compiling", job}` y el resultado llega con `cpp_compile_status`; `play` responde `mode:"starting"` mientras espera a la compilación. `sync:true` mantiene el modo anterior.
- **`force` descarta de verdad** (E8): `open_scene`, `new_scene`, `open_project` y `create_project` con `force=true` borran el autoguardado y no muestran el diálogo de recuperar.

### Cursor de los juegos
- `Input.setCursorLockMode("none" | "locked" | "confined")`, `setCursorVisible`, `getCursorLockMode` e `isCursorVisible`, como `Cursor.lockState` de Unity. Escape en el editor o perder el foco lo sueltan sin cambiar el modo del juego; un clic en la vista lo vuelve a aplicar.

## 2.6.2 (sin publicar)

### Render
- Sombras de contacto: ya no se cortan de golpe a 60 m (se funden en el último tercio de la nueva `contact_shadow_distance`, 60 m por defecto, en Post-procesado > Efectos) y nunca pasan del 85 % del alcance de las cascadas (solas eran manchas negras sueltas). Su largo sigue el texel de las cascadas de forma continua (antes saltaba en cada corte de cascada), el grosor deja siempre margen sobre el sesgo de lejos, el fundido en el borde de pantalla es de 16 px (era el 5 % de la imagen: se borraban antes del borde de la vista) y no se aplican a la hierba (su depth es ruido: motas negras).
- Luz volumétrica: la sombra del sol en el aire se desvanece al final de la última cascada igual que en el suelo (antes las columnas oscuras de la niebla acababan en un corte).
- `cramion_render_bench --far [--hour H]`: escena larga con niebla volumétrica para ver estos fundidos.

### Memoria en el streaming
- **Presupuesto de VRAM con LRU** (`streamModels`): por encima del 80 % del presupuesto que da `VK_EXT_memory_budget`, salen primero los modelos que hace más tiempo que no se ven (con al menos 1 s fuera de vista), aunque no lleven `render.streaming.IdleSeconds`, y el detalle de texturas baja a los 0,5 s en vez de a los 3 s. Lo que se expulsa se descuenta (estimado) hasta la siguiente medida de la VRAM, para no vaciarlo todo en ese medio segundo. Por debajo del 60 % no sale nada visto en los últimos 30 s, así que girar la cámara y volver ya no obliga a resubir. Antes la expulsión iba solo por tiempo: sin presupuesto, una escena con más variedad que VRAM hacía paginar al driver (tirones y riesgo de `ErrorDeviceLost`).
- **Trazado de rayos sin fijar modelos enteros**: al expulsar un modelo o cambiar el detalle de sus texturas con la escena de rayos construida, solo se quedan sus texturas (lo único que lee esa escena, porque los triángulos ya los copió). Mallas, descriptor sets y uniformes salen como los demás. Antes se quedaba el `SkinnedModel` entero hasta la siguiente reconstrucción: con RT, expulsar no liberaba nada y un cambio de detalle duplicaba el modelo. El log de `[Streaming]` cuenta ahora «texturas fijadas por RT».
- **RAM de los modelos sin uso** (`RenderSync::releaseIdleModelMemory`): un modelo fuera de la GPU y sin ninguna instancia durante `render.streaming.CpuReleaseSeconds` (30 s) suelta los píxeles de sus texturas que tienen archivo. Quedan «perezosas», como las de los `.crmat`, y al volver se releen de la caché BC en el hilo de streaming. Una pasada por segundo y como mucho 4 modelos por pasada. Se apaga con `render.streaming.ReleaseCpuTextures=0`. Antes cada modelo que había salido alguna vez se quedaba con todas sus texturas en la RAM hasta cambiar de escena.
- **Caché de texto de prefabs con tope** (`ScriptSystem::prefabText`): LRU de 48 MB. Antes guardaba para siempre el texto de cada prefab instanciado, y recorrer Ashbound (1780 celdas) eran unos 173 MB.
- **Formas de física**: `mesh_shapes` y `runtime_shapes` se podan; sale lo que solo tiene la caché (ningún cuerpo lo usa) en dos pasadas seguidas, cada 600 sincronizaciones. Antes solo se vaciaban al cambiar de escena, y una forma vieja podía quedar ligada a la dirección de una malla ya liberada. `runtimeMeshShape` recorre solo el tramo de su malla, no el mapa entero por cada cuerpo.

### Trabajo repetido en el streaming
- **Vegetación sembrada por bosque** (`RenderSync::syncFoliage`): cada `Foliage` tiene su firma propia (parámetros, posición, agua y los terrenos que pisa) y su siembra se guarda en caché. Al entrar o salir una celda solo se siembra la nueva; las demás se copian de la caché (y no se hace la foto del terreno de las que ya están). Antes cada celda volvía a sembrar todos los bosques cargados (en Ashbound, 1569 de las 1780 celdas traen uno). La caché se vacía al cambiar de escena y se poda por antigüedad pasadas las 512 entradas (unos 5 KB cada una).
- **Recorridos sin lo desactivado** (`World::forEachActiveDepthFirst`): no baja a los hijos de una entidad desactivada y la entidad ya no tiene que subir por sus padres con `activeInHierarchy`. Lo usan los recorridos de cada frame de `RenderSync` (actores, luces, cámara principal, agua y cámaras con Render Texture), la cámara principal del editor (audio) y la del juego, y el `Profiler` del juego. Las celdas que el juego deja desactivadas en caché y los mapas ocultos (Valley, ChaosProps: unas 30-40 mil entidades) ya no se visitan en cada frame.
- **Estados de animación**: la tabla por entidad solo se recorre para olvidar cuando sobra algún estado (antes, entera en cada frame con miles de props estáticos), y el índice entidad → actor reserva su tamaño antes de rehacerse.
- **Caché de texturas de la GPU** (`SkinnedModel.cpp`): una textura que otro hilo de streaming ya está decodificando y subiendo no se vuelve a hacer; el segundo hilo espera a que termine (con tope de 2 s) y depende de su lote. Antes, con `CRAMION_STREAM_THREADS=3` y celdas que traen los mismos materiales, cada hilo decodificaba (o comprimía a BC7) y subía la misma imagen. La clave de las texturas perezosas (las de los `.crmat`) incluye ahora su uso (sRGB o lineal, BC1/BC7): la misma imagen como albedo y como máscara compartía el formato del primero que llegaba. La ruta se normaliza en la clave (separadores y, en Windows, mayúsculas).

### Carga y streaming sin tirones
- **`Scene.instantiateAsync` / `Scene.destroyDeferred`** (nuevo, `SceneStreamingApi.cpp`, `ecs::PrefabSpawn`): el prefab se lee y se parsea en los hilos de IO (con caché LRU de documentos ya parseados, `scene.PrefabCacheMB` = 192 MB estimados en memoria —8 veces el texto, lo que ocupa el JSON parseado—, y la fecha del archivo como mucho cada 2 s) y sus entidades se crean por tandas con `scene.SpawnBudgetMs` (2 ms) por frame bajo una raíz desactivada que se activa una sola vez al final; el remapeo de referencias también va por tandas. Devuelve un id: `Scene.spawnProgress(id)` (0..1, -1 si falla), `Scene.spawnResult(id)` (la raíz, una vez), `Scene.cancelSpawn(id)` (lo ya creado se borra como `Scene.destroy`, con sus avisos) y `Scene.preloadPrefab(ruta)`. `Scene.destroyDeferred(e)` lo desactiva al momento y lo borra de las hojas hacia arriba con `scene.DestroyBudgetMs` (1 ms), con los mismos avisos que `Scene.destroy`. Medido antes: 9-43 ms por celda de Ashbound y 265-491 ms por `Valley.crprefab` en un solo frame. `Scene.instantiate` sigue igual (síncrono).
- **Especies de árboles estables** (`RenderSync::syncFoliage`): las especies y ajustes de la vegetación los decide un bosque «dueño» fijo mientras siga activo (si sale, otro con las mismas especies; con varios y ninguno igual, se quedan las de ahora). Antes era el primer `Foliage` de la vista de EnTT, que cambia con cada celda que entra o sale: cada alta o baja de celda rehacía las 9 mallas de árbol y cambiaba la forma de todos los árboles del mapa (70-135 ms medidos en «Vegetacion» por operación).
- **Especies sin `waitIdle`** (`FoliagePass::setSpecies`): si cambian, las mallas se construyen y suben en segundo plano (`VulkanDevice::runTask`) y `pollAsync` las cambia al estar listas; las de antes se retiran a los frames en vuelo. Antes paraba toda la GPU y construía en el hilo principal (era el sospechoso principal del `ErrorDeviceLost` de `cramion_stream_bench --rt 0`, pero no era la causa: la encontró la ronda R1, más abajo).
- **`VulkanDevice::waitIdle` toma también la cola de transferencia**: `vkDeviceWaitIdle` exige acceso exclusivo a todas las colas y un hilo de streaming podía enviar a la vez a la de transferencia. Un `ErrorDeviceLost` en `waitIdle` durante el desenrollado de otra excepción ya no acaba en `std::terminate` (se avisa en el log y sigue la primera).
- **Culling en GPU con crecimiento geométrico** (`GpuCulling::setClusters`): x1,5 y con margen (mínimo 4096 clústeres) y sin encoger. Antes se recreaba a la medida justa con un `waitIdle` cada vez («Culling en GPU: 5094 / 5096 / 5098… clusteres», decenas seguidas al cargar celdas).
- **Escena de rayos**: los modelos y variantes que entran por streaming la reconstruyen como mucho una vez cada 4 s (se juntan); antes, 1 s después de cada uno (100-1000 ms cada reconstrucción con `waitIdle`). Un modelo que ya tuvo BLAS la conserva aunque se quede sin instancias (antes, cada celda que salía y volvía pedía otra reconstrucción entera). Con las especies estables ya no se reconstruye en cada celda con árboles. Banco (4 ciclos): de ~212 reconstrucciones a 19-24; siguen las de los modelos que vuelven tras la expulsión por streaming (pendiente: BLAS incremental).
- **`cramion_stream_bench --async [ms]`**: instancia las celdas como `Scene.instantiateAsync`. Medido con Ashbound (RTX 4060 Ti, 4 ciclos): «Vegetacion» de 70-135 ms a 0 en los frames de alta y baja; RenderSync en el frame de instanciar de 82 ms de media a 1,7; con `--async`, instanciar pasa de 10 ms de media (p99 22) a 2 ms como máximo; frame caliente p95 de 198 a 14,5 ms. `--rt 0` perdía el dispositivo: arreglado en la ronda R1 (más abajo).
- **`.crshader` en segundo plano** (`render.AsyncSurfaceShaders`): la primera vez que un material lo usa se compila en un hilo y mientras se ve con el shader estándar; al terminar se rehacen sus materiales. `RenderSync::surfaceShader` (editor, MCP, auto-prueba) sigue siendo síncrono y espera a la pendiente. Medido antes: 661 ms en un frame al entrar la primera antorcha.

### Integración y medidas
- **`Scene.instantiate` (síncrono) más barato**: `ecs::instantiatePrefab` ya no copia en profundidad todos los registros del prefab (recorre los del documento), y `parse()` de `Prefab.cpp` devolvía con `?:` una copia del documento entero (ahora se mueve). Banco: `instantiatePrefab` de 9,4 ms de media (p99 28, máx. 43) a 5 ms (p99 10,7, máx. 15,7) por celda de Ashbound.
- **Especies de árboles con histéresis**: sin bosque dueño y con un solo bosque activo distinto, se adopta solo si sigue solo 2 s (antes, en el acto). Con streaming, el primer bosque de una zona nueva está solo unos frames y adoptarlo cambiaba las especies y rehacía la escena de rayos entera en cada pasada (banco, 4 ciclos: de 17 reconstrucciones por especies a 1).
- **Log de la escena de rayos**: «Escena de rayos: se rehace por modelos / terrenos / especies de arboles» en cada reconstrucción, para atribuir los tirones.
- **Marcas de diagnóstico de la GPU** (`CRAMION_GPU_CHECKPOINTS=1`, NVIDIA: `VK_NV_device_diagnostic_checkpoints`): cada `markPass` y cada parte de las cascadas (actores, terreno, vóxeles, vegetación) deja una marca, y un `ErrorDeviceLost` en `waitIdle` imprime en qué marca iba la GPU («Ultimas marcas de la GPU»).
- **`ErrorDeviceLost` con el trazado de rayos apagado** (arreglado en la ronda R1, «Estabilidad» más abajo) (`cramion_stream_bench --rt 0`; Overthrow juega con `ray_tracing=0`). Fallaba: 3 de 3 en 4 ciclos con vegetación y a veces sin ella. No es la subida asíncrona (falla con todo síncrono y sin cola de transferencia), ni las especies, ni las sombras de los árboles, ni las sondas, ni las capas implícitas; las capas de validación y GPU-AV no dicen nada. Con las marcas, la GPU se para justo después de las cascadas del sol. Con un solo bloque de celdas no falla; con dos, sí. Siguiente paso: `VK_EXT_device_fault` (el driver lo tiene) o NVIDIA Aftermath.
- `Scene.cancelSpawn` borra lo ya creado con `destroyLater` (con los avisos de `Scene.destroy`), no con `World::destroy`.

### Estabilidad (ronda R1 del ROADMAP, 2026-10-20)

#### GPU
- **`ErrorDeviceLost` con el trazado de rayos apagado: arreglado.** La captura de la sonda de reflexión dibujaba las sombras y el G-buffer de la vegetación sin recortarla (`FoliagePass::recordCull`): usaba los comandos indirectos que quedaban en el buffer de ese hueco de frame, que justo después de adoptar instancias nuevas (`pollAsync`, antes de la sonda) era un buffer recién creado sin escribir y, tras cambiar las especies, llevaba los rangos de índices de las mallas viejas. `VK_EXT_device_fault`: «instrucción que falló» y «lectura no válida» durante la «captura de la sonda de reflexión» (la marca «Sombras: vegetacion» era la última de las cascadas de la propia sonda). Ahora la sonda recorta desde su cara (sin avanzar el viento ni tocar las estadísticas) y la vegetación no dibuja con comandos que no se recortaron con las instancias y mallas actuales (`draw_generation_`). `cramion_stream_bench --rt 0` (4 ciclos): 7 de 7 corridas sin fallo, más una sin vegetación y una con validación (0 errores); antes, 3 de 3 fallaban en el ciclo 2.
- **Informe de dispositivo perdido**: `VK_EXT_device_fault` siempre activo si la GPU lo tiene. `VulkanDevice::reportDeviceLost` junta las marcas NV (`CRAMION_GPU_CHECKPOINTS=1`), el fallo del driver (tipo y dirección), la GPU, el driver y la VRAM, y lo guarda una vez por proceso en `%LOCALAPPDATA%/Cramion/Crashes/DeviceLost-AAAAMMDD-HHMMSS.txt`. `drawFrame` lo captura, llama al aviso de `VulkanDevice::setDeviceLostHandler` (el editor autoguarda la escena ahí) y relanza; después no dibuja. El editor dice al salir dónde quedó el informe.
- **Esperas a la GPU con tope** (`VulkanDevice::waitFence`): 10 s por defecto, `CRAMION_GPU_TIMEOUT_MS` (0 = sin tope), aviso en el log a los 2 s. Un cuelgue se trata como dispositivo perdido, con su informe, en vez de dejar el programa colgado. La usan `submitOneTime`, `GpuTicket::wait`, la fence del frame y la de la sonda.
- **Etiquetas de `VK_EXT_debug_utils`** por pase (`markPass`) con la validación activa, para RenderDoc y Nsight.
- **Cola de retirada por fence** (`VulkanDevice::retireAfterGpu` + `keepAlive`): un envío vacío con fence cubre todo lo enviado antes a la cola de gráficos y `collectAsync` suelta los recursos. Sin `waitIdle` al cargar una textura de decal, al recompilar un `.crshader`, al borrar texturas de UI ni al crecer el culling en GPU o el vidrio; los sets de cada frame pasan a lo nuevo cuando le toca a ese frame, y la visibilidad nueva del culling se borra en la GPU (`fillBuffer`) en vez de con `submitOneTime`. Las Render Textures esperan solo a los frames en vuelo (`waitFramesInFlight`) y solo si algún material las usa.
- La captura de la sonda ya no deja sus recuentos en las estadísticas de la vegetación del frame de pantalla (la copia de lectura solo se hace en las vistas que cuentan).

#### Núcleo y assets
- **JobSystem sin cierres por excepciones**: una tarea que lanza ya no acaba en `std::terminate`. Se avisa en el log con su nombre (`schedule(..., "Nombre")`, `scheduleIo`), el contador del grupo baja siempre (guarda RAII: quien espera ya no se cuelga) y `wait` / `parallelFor` vuelven a lanzar la primera excepción en el hilo que espera (`parallelFor` espera antes a todos los trozos). Nuevos `JobCounter::failed()`, `JobStats::failed` y `jobs::setFailureReport`. Cada trabajador instala su manejador de `std::terminate`: informe con la tarea en curso (cerr y `%TEMP%/cramion_jobs_terminate.txt`) antes del de la aplicación.
- **FBX con piel y sin tomas**: se importa como pieza animada con su esqueleto (antes, estático partido por nodos); basta con dos huesos distintos. La lectura de comprobación ya no carga materiales, texturas incrustadas, luces ni cámaras.
- **FBX con una toma rota**: si `ValidateDataStructure` lo rechaza, se relee sin post-proceso y `repairAnimations` quita las pistas nulas, vacías o con valores no finitos y las tomas sin pistas válidas, y alarga la duración si las claves pasan de ella (un aviso por arreglo); después se aplican los mismos pasos, validación incluida. Antes se rechazaba el modelo entero. También en `loadAnimationClips`. (Falta ufbx como cargador.)
- **`create_model_materials`**: los nombres genéricos (`Material`, `Material.001`, `lambert1`, `standardSurface1`, `Default`, `DefaultMaterial`, `phong1`, `blinn1`, `No Name`, `pCube1`…) ya no emparejan texturas, y la coincidencia es por palabras completas («Gear» con «OrcGear_BaseColor»; antes bastaban 3 letras: «Ore» cogía «Forest»). Se busca en la carpeta del modelo, en las `Textures` de sus carpetas padre hasta `Assets` y junto al original; antes, en todo `Assets/`.
- **LOD del follaje**: los materiales con recorte por alfa (por la textura, la cabecera PNG/TGA/DDS, `base_color.w < 0.5` o el nombre) se simplifican sin `Prune` ni `simplifySloppy` y con los bordes de las cartas fijos. Antes las hojas y briznas desaparecían a media distancia (prueba: de 6000 a 187 triángulos; ahora 6000 en todos los niveles).

#### Scripts de C++
- **`onEnable()` / `onDisable()`**: desactivar el script o su objeto ya no destruye la instancia; deja de recibir `start`/`update`/`fixedUpdate`/`lateUpdate` y colisiones y conserva sus variables (pool de objetos). Reactivarlo llama a `onEnable` sin `awake` ni `start`. Solo destruir el objeto, quitar el componente o cambiar de clase llama a `onDisable` + `onDestroy`. Orden: `awake`, `onEnable`, `start`. `sync()` hace un `activeInHierarchy()` por script en vez de dos.
- **La API desde otro hilo** ya no corrompe el canal con el motor: no se envía, devuelve un valor vacío y avisa en la Consola desde el hilo del script, con el nombre de la llamada y cuántas veces se hizo. Lo comprueban el SDK y, como red de seguridad, `CramionScriptHost`.
- **Un viaje al proceso por fase** (`Op::CallMany`): todos los pasos de `fixedUpdate`, las colisiones, `start`+`update`+`lateUpdate` y el cierre al parar. El tiempo máximo sigue siendo por llamada (`Block::progress`) y un fallo se atribuye a su script; un proceso que no conoce `CallMany` recibe los eventos uno a uno. `script.cpp.BatchCalls=0` lo apaga; `Stats::requests` cuenta los viajes. Medido (300 scripts vacíos): 600 viajes y 0,75 ms por frame uno a uno, 1 viaje y 0,31 ms en lote. Falta saltar los virtuales no sobrescritos y juntar callbacks, mensajes y `Create`.

#### Editor y plataforma
- **Autoguardado de la escena** (Editar > Autoguardado, cada 2 min por defecto): la instantánea de deshacer se escribe en un hilo en `Library/Autosave/<escena>.crscene.autosave` (temporal + rename), y también al cerrarse por un error (SEH, `terminate`, `abort`, el aviso de dispositivo perdido y una excepción que salga del bucle). Al abrir la escena, si su autoguardado es más nuevo, el editor ofrece Recuperar o Descartar; Recuperar se deshace con Ctrl+Z. Preferencias en `%LOCALAPPDATA%/Cramion/Settings/EditorSafety.ini`.
- **Release con símbolos** (`CRAMION_RELEASE_PDB=ON` por defecto, Clang en modo MSVC): `-g -gcodeview` y `/DEBUG:FULL /OPT:REF /OPT:ICF` (mismas optimizaciones). `cramion_package` archiva los `.pdb` de cada versión en `build-release/symbols/<versión>/` (con `SIMBOLOS.txt` y los SHA-256 de los `.exe`) y en `Cramion-<versión>-win64-symbols.zip`, aparte del paquete. `-DCRAMION_RELEASE_PDB=OFF` lo apaga.
- **MCP con token de sesión**: el editor escribe un token aleatorio de 256 bits en `%LOCALAPPDATA%/Cramion/mcp-token-<puerto>` y lo exige (`Authorization: Bearer` o `X-Cramion-Token`, 403 si falta); con el token se rechaza toda petición con `Origin`, y siempre se exige `Host` local (DNS rebinding). `GET /health` no lo pide. `CramionMcp.exe` y la Terminal (IA) lo mandan solos; la casilla «Exigir token MCP» (ventana MCP, activada por defecto) lo apaga para clientes HTTP antiguos.

#### Cambios a tener en cuenta
- **MCP**: los clientes HTTP directos (`claude mcp add --transport http cramion http://127.0.0.1:7777/mcp`) reciben 403. Pasar al puente (`claude mcp add -s user cramion -- "D:\CramionEngine\CramionMcp.exe" --port 7777`), mandar el token o desmarcar «Exigir token MCP».
- **Scripts de C++**: desactivar y reactivar ya no repite `awake`/`start`; el reinicio de un objeto reutilizado va en `onEnable`. El bloque de memoria compartida cambia (`progress`): el motor y `CramionScriptHost` tienen que salir del mismo build.
- **JobSystem**: `wait()` vuelve a lanzar la excepción de una tarea del grupo (antes, `std::terminate` en el trabajador).
- **GPU**: una espera de más de 10 s (un horneado enviado en un solo bloque) se trata como dispositivo perdido; `CRAMION_GPU_TIMEOUT_MS` la sube.
- **Release**: con PDB, compilar usa más memoria y tiempo.

#### Integración y medidas
- Compila entero `build-release` (Windows y Android arm64) sin avisos nuevos. Arreglado en la integración: `VulkanDevice.h` no declaraba `VulkanDevice` antes de `GpuTicket` (Android no compilaba: el `friend` solo vale como declaración en MSVC); el editor registra `setDeviceLostHandler` (autoguardado antes de relanzar); dos avisos (`getenv` en `McpBridge.cpp`, `localtime` en el modal de recuperación) y las macros redefinidas de `PlayerMain.cpp`.
- Pruebas: 60 de 61 suites pasan; `CramionFeatures21Tests` sigue con los 2 fallos de lightmaps de antes (143/145). `CramionCppScriptTests` (75 comprobaciones, con las nuevas de `onEnable`/`onDisable`, otro hilo y lote) falló una vez en las dos de clang-format y pasó al repetirla. SDK regenerado con `cramion_sdkgen`: sin cambios.
- `cramion_stream_bench` (Ashbound, RTX 4060 Ti, 4 ciclos), frames calientes: `--rt 0` p95 13,1-14,0 ms, p99 20,2-23,5, máximo 1010-1149 ms; con RT p95 15,1, p99 21,9, máximo 1709 ms (reconstrucciones de la escena de rayos, pendiente de la escena incremental, más el primer árbol). Antes de la ronda, con el arreglo de la sonda: p95 13,2-14,5, p99 20,0-21,7, máximo 996-1077 ms. El máximo es el primer árbol: `FoliagePass::createTextures` genera las texturas en el hilo principal para calcular el hash aunque estén en la caché BC7 (pendiente: pasarlo a segundo plano).

### Editor rápido con escenas grandes (ronda R2 del ROADMAP, 2026-10-20)

#### Deshacer y prefabs
- **Deshacer por diferencias por entidad y componente** (`EditorHistory.cpp`, ROADMAP 2 #10): la instantánea se guarda una vez y por entidad (su registro JSON, el de las escenas), y cada paso lleva solo el antes y el después de las entidades que cambiaron y el orden de los hijos. Para saber qué cambió se calcula una huella de cada entidad desde sus componentes, sin crear JSON, por pools de EnTT y repartida entre los hilos del JobSystem; solo las que difieren se serializan. Así entran los cambios del Inspector, los gizmos, el MCP y las herramientas sin que cada sitio avise. Ctrl+Z aplica solo esas entidades y, dentro, solo los componentes que difieren; lo borrado vuelve con su UUID, sus hijos y su sitio. Antes cada acción serializaba el mundo entero y cada Ctrl+Z reconstruía todas las entidades. Hasta 500 pasos (eran 200) con el mismo tope de 256 MB, que ahora cuenta también la instantánea. `editor.undo.Parallel=0` lo deja todo en el hilo principal. Medido (`CramionHistoryTests`, 10 000 entidades): un paso con un cambio 0,22 ms y deshacerlo 0,21 ms.
- Lo que hace el MCP entra en su propio paso (`flushCommit` tras `pollMcp`). Zonas nuevas del perfilador: «MCP (pollMcp)», «Deshacer (flushCommit)», «Deshacer: huellas / registros / aplicar / instantanea» y el contador «Deshacer: entidades en el paso»; un paso de más de 16 ms se explica en la Consola. El origen flotante ya no es un paso: cada paso guarda su origen y recoloca sus raíces al aplicarse.
- **`recordPrefabOverrides` solo en las instancias tocadas** (ROADMAP 2 #11), con el `.crprefab` parseado en caché por ruta, fecha y tamaño (`ecs::parsePrefabText`, `ecs::ParsedPrefab`). Antes cada paso volvía a parsear cada prefab dos veces por instancia y serializaba todas las instancias.
- **Entrar en Play y cambiar a una pestaña de prefab ya no reserializan el mundo**: el texto se arma con los registros del historial (`ecs::assembleScene`). El autoguardado lo arma en otro hilo, como mucho unos 3 s por detrás del último paso. Parar Play y volver a una pestaña siguen rehaciendo el mundo desde el texto (falta el segundo `ecs::World`).
- API nueva del núcleo: `ecs::serializeEntityRecord`, `ecs::applyEntityRecord`, `ecs::assembleScene`, `ecs::SceneHeader` y `ComponentType::pool`.

#### Física, selección y Escena
- **Física de edición incremental** (`physics.IncrementalEditSync`, `physics.EditSyncChecksPerFrame`; ROADMAP 2 #12): en edición, la lista de colliders solo se rehace cuando cambia la estructura del mundo, y ya sin lo desactivado. Cada frame solo se miran los que se movieron (`Transform::version`), los avisados (el Inspector con `PhysicsSystem::touchEdit`; cada acción, deshacer y rehacer con `touchAllEdit`), los que esperan algo (terrenos, mallas sin cargar o generadas) y una tanda rotatoria de 256. Antes se ordenaban y firmaban todos los colliders en cada frame. Simulando, todo sigue igual.
- **Iconos y clic de la Escena** por las vistas de sus componentes y solo lo activo; antes recorrían el mundo entero en profundidad. El clic elige el icono más cercano (a menos de 15 px) y los seleccionados se dibujan encima.
- **Selección con conjunto** (`SelectionSet`, `EditorSelection.h`): `isSelected` en O(1) y `topLevelSelection` en O(n·profundidad); antes las dos eran búsquedas lineales, cuadráticas con muchos seleccionados. Ya no admite duplicados. Falta la caché de valores mezclados del Inspector.
- **Segundo plano configurable** (Editar > Segundo plano, `%LOCALAPPDATA%/Cramion/Settings/EditorBackground.ini`): Ahorro (la interfaz a 10 fps y la escena cada 2 s, como antes), Vista en vivo o Sin límite, de 5 a 60 fps. Minimizado, en otro escritorio virtual o tapado entero por otra ventana (el juego a pantalla completa) no dibuja la escena. Espera con temporizador de alta resolución: con `Sleep`, los 10 fps salían a 5-8. Cargando un proyecto o una escena ya no se limita.

#### Assets
- **Recarga en caliente de assets editados en disco** (`assets::FileWatcher`: `ReadDirectoryChangesW` o inotify en su hilo; 300 ms sin cambios, como mucho 2 s; ROADMAP 2 #9): modelos (`.crdata`), materiales, texturas de los `.crmat`, clips (`.cranim`), Animator Controllers, bases de Motion Matching, prefabs, `.crshader` y vídeos. Lo nuevo se lee en otro hilo y los modelos se vuelven a subir en los hilos de streaming (`VulkanRenderer::reuploadModelAsync`): mientras, se ve el de antes, sin `waitIdle`. La GPU deja de compartir la textura vieja de un archivo cambiado (`gfx::invalidateSharedTextureFile`). Antes solo se recargaban prefabs y `.crshader`. Falta: reimportar al cambiar el FBX de origen; imágenes de UI, sprites, decals, capas de `.crterrain` y texturas incrustadas en `.crdata`; vigilante en macOS.
- **Rescan incremental** (`AssetDatabase::scanPaths` / `applyScan`): solo se releen las rutas avisadas, en un hilo de disco, y se distingue nuevo, borrado, movido y modificado (por la fecha). Antes cada aviso recorría `Assets/` entero en el hilo principal. Si se pierden avisos, se recorre todo como antes.
- **Mover o renombrar en el panel Proyecto actualiza las referencias por ruta en todo el proyecto** (`assets::rewriteProjectReferences`; ROADMAP 2 #21): audio, imágenes de UI, scripts, vídeos, texturas de materiales y escenas, en todas las escenas, prefabs, materiales y demás JSON (en paralelo, temporal + rename), en la escena abierta (todos los componentes, por reflexión, como un paso de deshacer) y en las otras pestañas, con un aviso de cuántos archivos cambió. Antes solo se arreglaban los VideoPlayer de la escena abierta. La reescritura en disco no se puede deshacer.

#### World Partition
- **Regiones cargadas en el editor** (ROADMAP 2 #13, como las Loaded Regions de Unreal 5): con «Celdas en disco», el editor ya no carga la escena entera. Carga las celdas a un radio de su cámara (256 m por defecto, ajustable), las fijadas en Ventana > Regiones cargadas (cuadrícula con clic, recuadro, «Cargar selección», «Cargar todo», «Descargar todo») y las de lo seleccionado. Las lee en otros hilos y las recrea con `wp.RestoreBudgetMs`; lo que descarga se desactiva al momento y se borra por trozos con `wp.EditorDestroyBudgetMs` (1 ms), y guardar cada celda está acotado con `wp.EditorUnloadBudgetMs` (4 ms). Abrir la escena no lee ninguna celda.
- Guardar escribe también las celdas descargadas, incluidas las editadas que siguen en la caché de la sesión. Las regiones fijadas y el radio se guardan en `Library/WorldPartition/<escena>.regions`.
- Al dar Play, el World Partition del juego toma las celdas descargadas del editor sin leerlas. Al parar Play o volver de una pestaña, las celdas que la instantánea no tenía enteras vuelven de su archivo. Entrar y salir celdas no crea pasos de deshacer (el historial se pone al día sin paso). Construir HLOD carga antes todas las celdas.
- `World::releaseUuids` y `ecs::parsedRootUuid`. WorldPartitionTests: 96 comprobaciones (radio, fijadas, borrado por trozos, guardar lo descargado, Play que hereda y el mundo rehecho).

#### Cambios a tener en cuenta
- **Deshacer**: un componente que cambia al deshacer se quita y se vuelve a poner (el Transform se escribe en su sitio); las entidades que no cambian conservan su estado de ejecución (antes se rehacía todo). Las funciones `reflect` de los componentes se llaman desde varios hilos con un visitante que solo lee; si alguna tuviera estado mutable, `editor.undo.Parallel=0`.
- **Física en edición**: un collider o Rigidbody cambiado sin mover la entidad, sin Inspector y sin acción de deshacer se recoge en la tanda rotatoria (hasta n/256 frames: unos 3 s con 50 000 colliders a 60 fps). `physics.IncrementalEditSync=0` vuelve a lo de antes.
- **Clic en iconos superpuestos**: elige el más cercano, no el primero de la jerarquía.
- **World Partition**: hornear luz, navmesh y static batching solo ven las celdas cargadas (pulsar «Cargar todo» antes). Lo editado y luego descargado vive en la caché de la sesión hasta guardar; el autoguardado solo tiene lo cargado.
- **Recarga de modelos**: un modelo con otra jerarquía reinicia las animaciones de sus objetos; las formas de colisión de malla y la escena de rayos siguen con las viejas hasta Play o cambiar de escena.

#### Integración y medidas
- Compila entero `build-release` (Windows y Android arm64-v8a y armeabi-v7a) sin avisos nuevos. Arreglado en la integración: `commit()`, deshacer y rehacer no avisaban a la física incremental (el `touchAllEdit` se había perdido al juntar los cambios de `EditorApp.cpp`). Nueva suite `CramionHistoryTests` (94 comprobaciones, en un hilo y en paralelo: campos, componentes, borrar y recrear con hijos, orden, cambio de padre, texto armado, origen flotante y 10 000 entidades).
- Pruebas: 61 de 62 suites pasan; `CramionFeatures21Tests` sigue con los 2 fallos de lightmaps de antes (143/145). SDK regenerado con `cramion_sdkgen`: sin cambios.
- `cramion_stream_bench --rt 0` (Ashbound, RTX 4060 Ti, 4 ciclos), frames calientes: p95 14,3 ms, p99 21,2, máximo 999 ms (el primer árbol, como en R1: p95 13,1-14,0, p99 20,2-23,5, máximo 1010-1149). Sin cambios: lo de esta ronda es sobre todo del editor. Falta medir dentro del editor: la «Física» en reposo con Ashbound con `physics.IncrementalEditSync` a 0 y a 1, y el segundo plano con el juego delante.

### Render, VFX, prefabs, API de scripts y mando (ronda R3 del ROADMAP, 2026-10-20)

#### Luces y materiales
- **Luces locales sin tope (clústeres)** (`VulkanRendererLights.cpp`, `light_clusters.glsl`): las 32 puntuales y 8 focos más cercanos que se ven siguen como siempre en `GpuLights`; todas las demás que tocan la vista van por clústeres (16×9 teselas × 24 rebanadas de profundidad exponenciales) a `lighting.frag` y al vidrio, con su mapa de sombra si tienen hueco. Antes `RenderSync` se quedaba solo 32 y 8 (Ashbound, ~1300 antorchas: casi todo el mapa a oscuras). `RenderSync` ordena con la distancia calculada una vez por luz y solo corta en `kMaxSceneLights` (16 384). El reparto lo hace la CPU en dos pasadas sin asignar memoria por frame; el buffer es por frame en vuelo, crece al doble y no usa `waitIdle`. Hasta 255 luces por clúster (las más cercanas). Sin sombras por rayos, niebla volumétrica, agua ni VFX; los rayos no las ven. `VulkanRenderer::clusteredLights()`.
- **Transparentes que no son vidrio**: `.crmat` con `"blend": "alpha"` (iluminado, premultiplicado: escudos, hologramas) o `"additive"` (y `"glass"`, el de antes): luz del sol con su sombra, de las luces principales, de las de clúster y del entorno con su sonda. La emisión se suma en todos (también en el vidrio) y entra en el bloom. Los transparentes se dibujan de atrás adelante.
- **Sin luz (Unlit)**: `"unlit": true` en el `.crmat`: el color tal cual más su emisión (opaco: modelo 8 del G-buffer; transparente: `glass.frag`). No en el modo compatible, ni en `.crshader` ni en el Shader Graph.
- **Color de vértice**: COLOR_0 del FBX/glTF se importa (RGBA8 aparte, sin engordar el vértice de 80 B), se guarda en la caché (versión 13) y en el `.crdata` (bloque al final de la pieza; los antiguos se siguen leyendo: `CrData.cpp` lee cada pieza hasta su final) y llega a todos los caminos de vértices (normal, teselado, meshlets, static batching, UV2 de lightmap): `VERTEX_COLOR` en los `.crshader`, el nodo «Color de vértice» del Shader Graph (antes blanco) y `"vertex_color": true` en el `.crmat` (multiplica al color base). **Hay que reimportar los modelos.**
- **Parámetros por instancia**: `MeshRenderer` tiene `tint`, `alpha`, `emission_scale` y `receive_decals` (Inspector y `setField("MeshRenderer", ...)`), sin otro `.crmat` y sin romper el instancing ni el lote por material: van en los 12 bytes libres del registro por instancia. Opacidad < 1 en lo opaco: disolución por tramado (la suaviza TAA/FSR/DLSS; esos dibujos pasan a la pipeline con recorte). Lo que tiene parámetros propios no entra en el static batching. La opacidad no se aplica a las sombras.
- **Decals por teselas**: solo los que tocan la vista ocupan los 64 huecos y cada píxel del G-buffer prueba solo los de su tesela de pantalla (16×9). «Recibe decals» por objeto (el indicador de un área ya no pinta al héroe).

#### `.crshader`
- **Ruido sin facetas**: `gradientNoise`/`gradientNoiseD` (con derivadas, 2D y 3D), `simplexNoise`, `fbmNoise(p, octavas)`, `ridgedNoise`, `voronoi`, `curlNoise`, `random` y `pcgHash/2/3`, con hash de enteros (PCG). `noise()` y `fbm()` no cambian.
- **`vertex()` con sombra y vectores de movimiento**: la sombra (cascadas, luces locales, mapas de lluvia y cielo) sigue el desplazamiento con su propia pipeline (`surface_shadow.vert/.frag`), y el frame anterior se evalúa con su pose y `TIME - DELTA_TIME`: banderas y olas por `TIME` ya no dejan estelas con TAA/FSR/DLSS. Nuevo `DELTA_TIME`. Mientras haya sombras de `vertex()` en escena (2 s desde la última), las cascadas siguen su turno como con el viento de la vegetación.
- **`domain transparent`** (`surface_forward.frag`): se dibuja en la pasada del vidrio (unlit, premultiplicado: color = albedo × alpha + emisión) y lee la escena con `sceneColor`, `sceneDepth`, `sceneLinearDepth`, `sceneWorldPosition`, `sceneEmission`, `depthFade` y `SCREEN_UV`: distorsión de calor, ondas de choque, refracción. Usar esas funciones sin `domain transparent` da un error claro con su línea.

#### VFX Graph
- **Salida «Cinta»**: tira continua entre las vivas ordenadas por edad. Ancho y color en la vida, de cara a la cámara o al eje Y del emisor, textura estirada o por longitud (sin costura cada 1024 repeticiones) y corte por tiempo. Nacen interpoladas en la posición del emisor dentro del frame (también con «Caudal por distancia»). Plantilla «Estela (cinta)».
- **Salida «Malla 3D»**: un modelo por partícula (vertex pulling, hasta 16 mallas y 65 536 vértices), giro al azar, por velocidad o fijo, y escala. Sin esperas a la GPU al subir la malla. Van en forward, sin sombra, con las caras traseras fuera.
- **Eventos en la GPU**: «Al morir: otro efecto» y «Al chocar: otro efecto» (probabilidad, rapidez mínima, velocidad heredada) hacen nacer partículas de otro `.crvfx` en ese punto el frame siguiente (subemisor, 512 eventos por efecto y frame; un solo nivel).
- **`prepare()` sin reservas por frame**: ya no reserva ~260 KB por frame y vista. Saltos de más de 20 m sin estela; `play()` no cuenta el salto del pool.

#### Prefabs
- **Plantillas de prefab compiladas** (`ecs::PrefabTemplate`, `compilePrefabTemplate`, `instantiatePrefabTemplate`; ROADMAP 2 #16): registros con el índice del padre, componentes ya leídos en cintas binarias (sus valores en el orden en que los visita su reflect) y referencias internas como índices (UUID nuevos antes de crear: sin pasada de remapeo). Se compilan en los hilos de IO y las usan `Scene.instantiate` (pasa a `SceneStreamingApi.cpp`), `Scene.instantiateAsync` y el pool, con la caché `scene.PrefabCacheMB`. Mismo resultado que por JSON (comprobado con celdas de Ashbound de 140 y 913 entidades y ChaosProps, 4406); instanciar es 9-15 veces más rápido (913 entidades: 6,3 → 0,7 ms; ChaosProps: 51 → 3,8 ms, a -O1). Si una cinta no casa con su componente, ese componente se lee del JSON.
- **Pool de objetos**: `Scene.pool(ruta, n)` (copias desactivadas, por tandas con `scene.SpawnBudgetMs`), `Scene.acquire(ruta, pos, rot, padre)` (Transform del prefab, onEnable; con el pool vacío crea una), `Scene.release(e)` (onDisable, a la raíz y de vuelta al pool; si no es de un pool, se destruye como `Scene.destroy`) y `Scene.poolCount(ruta)`. Una copia destruida por fuera sale del pool.

#### Scripts de C++
- **API por índice y en binario** (ROADMAP 2 #18): cada clave se resuelve una vez por sesión (`Rpc::ApiResolve`) y las llamadas van con su id y los valores en binario (`ApiCall`, `NativeApi::bridgeBinary`), sin JSON. Los set de propiedades y las funciones sin resultado (sin «Devuelve» en su `api::Doc`) van en el lote (`ApiCallSend`). Lado del motor: `setQuaternion` de 3,97 µs a 0,21 µs. Si el motor no da ids (fuera de Play, el proceso que describe las clases), se usa el JSON. Los scripts recompilan sin cambios; `kAbiVersion` no cambia (solo se añaden ops).
- **En lote**: `Entity::setQuaternion(Quat)` y `Scene::setTransforms(entidades, posiciones, giros, escalas, local)` (op `SetTransforms`, en trozos de 16 384); `Scene.setTransforms` también en la API normal (Visual Scripts y consola).

#### Mando
- **Mando en Windows y Linux** (ROADMAP 2 #20): hasta 4 mandos con conexión y desconexión en caliente. Windows: XInput (DLL cargada al vuelo solo de System32; los huecos vacíos se miran cada ~1 s y al enchufar algo) y DualShock 4 / DualSense por raw input HID, USB y Bluetooth (`CRAMION_GAMEPAD_HID=0` lo apaga). Linux: evdev con inotify. Llegan los mismos eventos `Gamepad*` que en Android, con `Event::gamepadIndex` y `gamepadKind`. Sin foco se sueltan los botones y se para la vibración (`Window::setGamepadsInBackground`).
- **Vibración**: `dm::setGamepadVibration(pad, grave, agudo, segundos)` e `Input.setGamepadVibration(...)` (XInput, informes HID de Sony, `FF_RUMBLE` en Linux). `Input.vibrate(ms)` en PC hace vibrar los mandos.
- **`dm::Input` con varios mandos**: consultas por mando, `gamepadCount`, `gamepadKind` y `activeGamepad`. Sin índice, cualquier mando: botones de todos, ejes del último usado. Zona muerta radial configurable (`setGamepadDeadZones`; antes por eje, mismo 0,15).
- **Dispositivo activo** para los iconos: `Input::activeDevice()` / `activeDeviceChanged()`; en scripts `Input.getActiveDevice()` / `Input.activeDeviceChanged()`. `Input.getGamepadButton/Down/Up/Axis` e `Input.isGamepadConnected` aceptan el número de mando (1..4); nuevas `Input.getGamepadCount()` e `Input.getGamepadType(n)`.

#### Cambios a tener en cuenta
- **Modelos**: la caché de modelos pasa a la versión 13 (se rehace sola); para el color de vértice hay que reimportar. Las herramientas externas que lean el `.crdata` sin usar el tamaño de cada pieza tropiezan con el bloque nuevo del final.
- **Scripts de C++**: una función cuyo `api::Doc` no dice «Devuelve» pero devuelve algo iría en lote y el script recibiría nil (el motor avisa una vez en la Consola). Los errores de lo que va en lote salen en la consola del motor (`[C++] Api::send: …`). El motor y `CramionScriptHost` tienen que salir del mismo build.
- **Mando**: el constructor de `dm::Window` (Windows y Linux) ya no es inline. Con DS4Windows o Steam Input el mismo mando puede verse dos veces (XInput y HID): `CRAMION_GAMEPAD_HID=0` o HidHide. La zona muerta radial se nota algo distinta en los sticks.
- **Vidrio**: su set pasa de 10 a 12 bindings (10 y 11, los clústeres). **VFX Graph** en modo compatible pide 10 storage buffers por shader (antes 7).
- **Juegos exportados**: no llevan la sombra de `vertex()` hasta que `EditorExport.cpp` escriba `<archivo>.shadow.vert.spv` (el cargador ya la busca).

#### Integración y medidas
- Compila entero `build-release` (Windows y Android arm64-v8a y armeabi-v7a) sin avisos nuevos. Arreglado en la integración: `VulkanRenderer::updateSurfaceShader` convertía un `vk::Pipeline` a `bool` (en armeabi-v7a los handles no dispatchables son enteros: no compilaba); las ranuras del puente binario (`NativeApi::slots_`) pasan a `std::deque`, para que una llamada anidada que resuelve otra clave no deje colgando la referencia de la que se está atendiendo; un comentario con «dFdx» en `surface_common.glsl` rompía la comprobación de `CramionShaderTests` (los vértices sin derivadas); `InputApiTests` cuenta las 5 funciones nuevas del mando; un aviso de función sin usar en `CoreApiTests.cpp`. `WindowX11.cpp` no se ha compilado entero (no hay cabeceras de X11 en Windows): compilarlo en Linux.
- Pruebas: 61 de 62 suites pasan; `CramionFeatures21Tests` sigue con los 2 fallos de lightmaps de antes (143/145). `CramionApiCoreApiTests` 128 (plantillas, pool, puente binario), `CramionCppScriptTests` 75 con el SDK nuevo. SDK regenerado con `cramion_sdkgen`: entran las funciones nuevas del mando (`Input.getGamepadCount/Type`, `setGamepadVibration`, `getActiveDevice`, `activeDeviceChanged` y el número de mando opcional); lo añadido a mano para el pool coincide con lo generado.
- `cramion_stream_bench --rt 0` (Ashbound, RTX 4060 Ti, 20 ciclos), frames calientes: p95 12,6 ms, p99 18,1, máximo 1159 ms (el primer árbol en el ciclo 2, como en R1 y R2: p95 14,3, p99 21,2, máximo 999). No empeora. Sin probar en GPU: una escena con luces por clúster, transparentes nuevos, cintas, mallas y eventos de VFX; tampoco el mando con hardware real.

### Ultra optimización (ronda R4 del ROADMAP, 2026-10-20)
- **Texturas de los árboles en otro hilo** (`FoliagePass::buildTextures` con `runStreamingTask`): generarlas cuesta ~1 s de CPU aunque estén en la caché de BC7 (su clave es el hash de lo generado), y se hacían en el hilo principal con los primeros árboles: el frame de 1000-2300 ms que quedaba en todas las rondas («el primer árbol»). Ahora se generan y suben en un hilo de streaming (la copia espera a su propio envío, no a la GPU entera); las primeras instancias esperan en `pollAsync` y entran en cuanto están (unos cientos de ms sin árboles la primera vez, en vez de parar el frame). Si fallan, no se dibujan árboles y no se reintenta cada frame.
- **Escena de rayos sin reconstrucciones en cadena**: un modelo que se dibuja sin estar en la escena se apunta en el acto y la siguiente reconstrucción le hace BLAS aunque para entonces ya no se dibuje. Antes solo entraban los que se dibujaban en ese momento: con celdas que salen antes de los 4 s de espera, cada reconstrucción se quedaba sin ellos y pedía otra (banco con rayos: 7 seguidas, 100-260 ms cada una).
- **TLAS con la capacidad ya usada** (`RayTracing::setInstances`): al rehacer la escena empezaba otra vez en 256 instancias y crecía x1,5 en los frames siguientes, con un `waitIdle` en cada paso (4-6 seguidos tras cada reconstrucción en Ashbound). Ahora se crea una vez con la mayor que hizo falta.
- **Sonda de reflexión sin parar la CPU**: la captura de cada cara tiene su propio hueco de frame (`kMaxFramesInFlight` 3: dos para la pantalla y `kProbeFrameSlot` para la sonda) con sus buffers, command buffer y fence; antes usaba el del frame y lo esperaba (~3 ms de GPU más ~4 ms esperando al frame anterior en cada cara). Antes de grabar copia al hueco de la sonda los clústeres, huesos y registros de lightmaps del frame; el cubo nuevo se cierra en `finishProbeCapture` en cuanto acaba su fence (unos 2 frames después). `TerrainPass::prepareView` escribe ahora los parámetros del terreno de su hueco (`writeParams`).
- `cramion_stream_bench --vsync`: medir con vsync, como se juega.
- **Desglose de los tirones**: `FrameTimings` separa dentro de los actores el streaming de la GPU, el culling, la escena de rayos y la TLAS, y aparte lo subido en segundo plano. `cramion_stream_bench` los imprime en cada frame lento y al final cuenta los frames de más de 16,6 / 33 ms por la parte mayor de cada uno.

#### Integración y medidas
- La ronda se cortó a mitad de la primera vuelta (se cerró la sesión que la llevaba); se terminó, revisó y midió aparte. Compila entero `build-release` (Windows y Android arm64-v8a y armeabi-v7a) sin avisos nuevos. Pruebas: 60 de 61 suites pasan; `CramionFeatures21Tests` sigue con los 2 fallos de lightmaps de antes (densidad por carta y un rebote más).
- `cramion_stream_bench` (Ashbound, RTX 4060 Ti, 20 ciclos), frames calientes, antes → después de la ronda:

| | p95 | p99 | máximo | > 33 ms | > 100 ms |
|---|---|---|---|---|---|
| `--rt 0` | 12,5 → 13,0 | 17,2 → 17,5 | 1099 → 29,7 | 1 → 0 | 1 → 0 |
| `--rt 0 --async` | 12,9 → 12,7 | 14,9 → 17,4 | 1047 → 20,1 | 1 → 0 | 1 → 0 |
| `--rt 1` | 14,1 → 9,1 | 17,8 → 11,3 | 1200 → 181 | 12 → 2 | 11 → 1 |
| `--rt 1 --async` | 14,8 → 9,0 | 17,4 → 10,4 | 2332 → 171 | 5 → 3 | 2 → 1 |

- Con la sonda en su hueco (medido después, mismo banco), frames calientes `--rt 0`: p95 13,0 → 9,3, p99 17,5 → 12,4, frames > 16,7 ms ~170 → 8 y ninguno por la sonda; con `--vsync`: p99 17,6 → 13,2, > 16,7 ms 224 → 4. El máximo (30-38 ms) es de un frame suelto de instanciar o RenderSync. Validación de Vulkan sin errores nuevos. Tras este cambio: compila entero `build-release` (con Android) y pasan 61 de 62 suites (`CramionFeatures21Tests`, los 2 de lightmaps de siempre).
- **Queda** (en `ROADMAP.md`): con rayos, 2 reconstrucciones de la escena de 80-180 ms la primera vez que entra cada modelo (falta la escena de rayos incremental).

### Lo que estaba a medias (ronda R5 del ROADMAP, 2026-10-20)
#### Trazado de rayos
- **Escena de rayos incremental**: cada modelo que entra por streaming se añade solo (su BLAS en el command buffer del frame, filas reservadas en la escena y buffers que crecen con una copia en la GPU), sin rehacer la escena entera. La TLAS se sustituye sin `waitIdle` y lo viejo se retira cuando la GPU acaba. Queda la reconstrucción entera para editar un modelo que ya está en la escena, cambios de terreno o de especies de árboles, y al pasar de ~1,5 veces los modelos iniciales.
- Sin `waitIdle` en la caché de sombras, la liberación de la escena de rayos en reposo y las Render Textures; la textura de un decal se decodifica en un hilo de streaming (unos frames en blanco hasta que llega).
#### LOD
- Modelos rígidos simplificados con `meshopt_simplifyWithAttributes` (UV y normal); `CRAMION_RIGID_LOD=old` vuelve al de antes.
- **LOD por modelo** en los ajustes de importación: Apagado / Automático / A mano. **LODs del archivo**: `Roca_LOD0`, `Roca_LOD1`… se importan como niveles (solo el LOD0 en la jerarquía).
- **Fundido con tramado** de 0,35 s al cambiar de nivel en los modelos rígidos (`CRAMION_LOD_FADE=0` lo quita). Sin fundido aún en personajes, sombras, mesh shaders y modo compatible.
#### Transparencias y Shader Graph
- Niebla en todo lo transparente (vidrio, `.crmat` alpha/aditivo, `.crshader` transparentes) y normal map en el vidrio (reflejo, brillo del sol y refracción).
- `domain transparent` de los `.crshader` **iluminado** (sol con sombra, luces principales y de clúster, sonda); `domain transparent unlit` es el de antes y `domain unlit` es opaco sin luz.
- **Shader Graph**: dominio Opaco / Sin luz / Transparente / Transparente sin luz y categoría «Escena» (UV de pantalla, color y profundidad de escena, posición y fundido por profundidad). En modo compatible los `.crshader` transparentes y sin luz caen al shader estándar manteniendo el dominio.
- **Partículas de distorsión**: mezcla «Distorsión» en el ParticleSystem (buffer RG16F que el composite usa para desplazar la escena).
#### Parámetros por instancia
- `INSTANCE_DATA(0..1)` en los `.crshader` (dos `vec4` por objeto sin romper el instancing; el registro por instancia pasa de 32 a 64 bytes) y `entity().setMaterialParam()` (tinte, opacidad, emisión, recibir decals y los dos `vec4`).
- Tinte y opacidad por entidad en las partículas; la opacidad se respeta en las sombras (tramado, y sin sombra a 0).
#### VFX y decals
- Humo de VFX iluminado de verdad: sol con sombra, luces principales y de clúster (en modo compatible solo las principales).
- **Decals**: atlas de texturas (array con mips que crece sin parar el frame), hasta 256 (antes 64) en un buffer propio, y canales normal, ORM y emisión, con sus botones en el Inspector.
#### Scripts de C++
- No se envían los eventos que la clase no implementa (`script.cpp.SkipEmptyEvents`): 300 scripts con solo `update` pasan de 600 a 300 viajes por frame.
- **Juego exportado (Windows)**: los scripts se cargan en el propio proceso, sin `CramionScriptHost` (`script.cpp.InProcess`, vuelve solo al proceso aparte si falla). Sin aislamiento: un fallo de memoria en un script cierra el juego.
#### Editor
- **Reimportar al cambiar el original** (`editor.assets.AutoReimport`, menú del panel Proyecto): un FBX reexportado se reimporta al volver al editor, o al momento si está dentro de Assets. No durante Play.
- Caché de valores mezclados del Inspector con muchos objetos seleccionados.
- Parar Play restaurando solo lo que cambió (`editor.play.IncrementalStop`, **apagado** por defecto).
#### Depuración de GPU
- Nombres de los recursos de Vulkan (buffers, imágenes, targets, G-buffer, command buffers, pipelines de compute, shaders) con la validación activa; `CRAMION_VK_SYNC_VALIDATION=1` y `CRAMION_VK_GPU_AV=1`.
#### Cambios a tener en cuenta
- Los juegos exportados con `.crshader` hay que volver a exportarlos (cambió el registro por instancia).
- `domain transparent` ahora se ilumina; para el comportamiento de antes, `domain transparent unlit`.

### Editor sin tirones, logos y pantalla de carga
- **Tirón de ~200 ms cada 2 s en el editor** (también con la escena vacía): mirar si cambiaron los scripts de C++ recorría Assets/ entero hasta tres veces en el hilo principal (peor en OneDrive). Ahora va en un hilo de disco.
- **Logos sin fondo negro**: los PNG del logo y del banner «Game powered by Cramion» eran opacos con fondo negro; ahora son transparentes (sin halo), y el `.ico` se regeneró en sus 7 tamaños.
- **Pantalla de carga de un proyecto**: recortaba trozos del banner viejo con coordenadas fijas (letras rotas sobre cajas negras); ahora dibuja el logo y «CRAMION» como texto.

### VFX Graph completo (petición de Keryan)
- **Cintas (Ribbon) de verdad**: bloque Initialize «Atributos de cinta» (id, tiras, ancho, giro, separación) para varias tiras sin unirse en un mismo emisor; suavizado Catmull-Rom / Hermite con 1-16 subdivisiones (fijas o adaptativas), orientación Cámara, Emisor, Vector propio o Lado propio con giro, UV Estirar, Distancia (no resbala) y Edad, con escala, desplazamiento y celda del atlas. Al destruir el objeto la estela ya no desaparece de golpe: se apaga sola. Plantilla nueva «Estela de proyectil».
- **Luz por partícula** (bloque Output «Luz por partícula»): las partículas vivas iluminan el mundo con las luces por clústeres (sin sombra), con radio, intensidad, caída física o lineal, máximo por emisor y prioridad; selección estable con fundidos de 0,1 s. Tope global `render.vfx.MaxParticleLights` (32) y por calidad (Baja 8, Media 16, Alta/Ultra 32). No llegan a la sonda ni al trazado de rayos.
- **`.crshader` transparente**: salida nueva `s.refraction` (y el pin «Refracción» del Shader Graph) para vidrio y agua que refractan sin fantasmas de lo que está delante. Arreglado el error **«sin renderizador»**: un `.crshader` compilado antes de que exista el renderizador se instala en el primer frame en vez de quedarse roto. La exportación a Android empaqueta también la sombra de `vertex()` (`.shadow.vert.spv`).
- **Flipbook con fundido** («Fundir cuadros»: sin saltos entre cuadros) y velocidad del flipbook al azar por partícula.
- **Eventos de la GPU con canales**: bloques Update «Emitir al morir», «Emitir al chocar» y «Emitir cada t s» escriben {tipo, posición, velocidad, color, valor} en un canal con nombre, y el bloque Spawn «Al recibir un evento de la GPU» hace nacer partículas ahí, sin pasar por la CPU (8 canales, 2048 eventos por canal y frame). Los scripts escriben en el mismo canal con `Effects.pushEvent(canal, tipo, posición, velocidad, color, valor)`; MCP `vfx_push_event`.
- **Partículas de malla**: hasta 3 modelos más por efecto (variantes con el bloque «Índice de malla» o LOD por distancia), un quad a partir de cierta distancia, orientación «Hacia la cámara» y «Fija» con rotación, escala al azar por eje, bloque Update «Velocidad de giro» (con rodar) y material `.crmat` (color, textura, emisión, opaco/alfa/aditivo, sin luz).
- **Distorsión**: mezcla «Distorsión» en quads, cintas y mallas (px a 1080p, mapa de normales o de alturas, lente blanda sin textura) sobre el mismo buffer que el ParticleSystem. `render.vfx.Distortion` y apagada en calidad Baja; sin coste si no se usa.
- **Escalabilidad por tipo de efecto**: cada `.crvfx` dice si es Héroe, Combate, Impacto o Ambiente y la calidad y la plataforma deciden distancia máxima, cuántos a la vez, cuántas partículas y qué salidas caras se apagan; al pasarse, no crear, quitar los lejanos o pausarlos. «Sin tipo» (lo de antes) no tiene límites. Pool de instancias reutilizadas, ráfagas y precalentado repartidos en varios frames, caja fija con recorte por la vista, orden de dibujo (`sort_order`) y estadísticas por tipo (editor y MCP `vfx_control stats`, `play_at`, `time_scale`). CVars `vfx.scalability`, `vfx.quality`, `vfx.platform`, `vfx.timeScale`, `vfx.prewarmFrames`.
- **Pequeñas mejoras**: ruido curl horneado en un volumen 32³ (una lectura por octava en vez de ~150 hashes; `vfx.curlNoiseBaked`), hasta 64 texturas por pase (antes 16, según el dispositivo) y escala de tiempo de los efectos.
- Arreglado: «Posición en malla» no sacaba ningún punto en el editor (leía la malla vacía del AssetManager).
#### Cambios a tener en cuenta
- El precalentado ahora se reparte en 6-16 frames (`vfx.prewarmFrames 1` para el de antes) y la turbulencia usa el ruido horneado, que se ve algo distinto (`vfx.curlNoiseBaked false`).
- Los efectos a los que se les ponga tipo se recortan por distancia y número según la calidad; los `.crvfx` de antes no tienen tipo y no cambian.
- Las partículas de malla no proyectan sombra y las opacas no escriben profundidad (se ordenan de atrás adelante).

## 2.5.1

**Novedad sobre la 2.4.13.** Memoria de la GPU con VMA y subidas por lotes en una cola de transferencia; mundos estáticos sin trabajo repetido por frame; trazado de rayos con una BLAS por geometría y tiling por material sin duplicar vértices; gama baja (GI horneada sin SVGF, sol horneado sin cascadas, ríos y ondas más baratos, distancia de sombras y LOD por gama); lightmaps UV2 (fases 0-2 del plan); vídeo en Android y FFmpeg opcional; World Partition con varias rejillas y Data Layers; red en coordenadas absolutas; Blueprints fase 2; y los parches de Keryan (39 de 44: render, mallas, texturas BC7, UI y ventana).

### Nueva imagen
- Nuevo logo (editor, iconos de los `.exe`, web y manual) y nuevo banner «Game powered by Cramion» de los juegos exportados.

### Memoria y subidas
- **VMA 3.3.0** (`CramionFX/vendor/vma`): `VulkanBuffer` y `VulkanTexture` ya no hacen una asignación de Vulkan por recurso; anillo de staging persistente de 64 MB (16 MB en modo compatible).
- **Un lote por modelo**: un command buffer y una fence; cola de transferencia dedicada si la GPU la tiene (`CRAMION_VK_NO_TRANSFER_QUEUE=1` la apaga); el modelo se instala cuando su fence acaba, sin bloquear.
- **Hilos**: los modelos van por un grupo propio de 3 hilos (`CRAMION_STREAM_THREADS`), los clips y los vóxeles por el `JobSystem`; fuera `std::async`.
- **Logs**: las líneas por modelo subido solo salen con `CRAMION_LOG_LEVEL=debug` o `CRAMION_VK_VERBOSE=1`.

### Mundos grandes y sombras
- **Identidad estable de los actores**: un objeto que entra o sale ya no redibuja las 4 cascadas ni hace copiar el `Animator` a todos los de detrás; los vectores de movimiento de los huesos también van por identidad.
- **Caché por entidad** del modelo resuelto y su variante, esfera por versión del Transform, sin `Animator` para lo que no se anima y cajas reutilizadas si nada cambia.
- **Modelo base de una variante**: no se sube ni se queda en la GPU si nadie lo dibuja tal cual.
- **Sombras**: rejilla de actores para las luces locales, proyectores fuera de la vista descartados (barrido hacia el sol), recorte por clúster en las cascadas, cada cascada solo con sus trozos de terreno y el terreno solo las redibuja si cambian sus trozos o alturas.

### Trazado de rayos y tiling
- **Una BLAS por geometría**: las variantes `.crmat` comparten triángulos y BLAS; cada textura entra una vez; los modelos sin instancias se saltan.
- **Tiling por material**: escala y desplazamiento de UV en un uniform (set 1, binding 9) en vez de reescribir los vértices; la variante comparte vértices e índices con su modelo.

### Gama baja
- **GI horneada sin SVGF** cuando no hay sondas dinámicas, y la palanca Gi a 0 mientras está horneada.
- **Sol horneado sin cascadas** si no las lee nadie (volumétrica, agua, fluidos o vidrio).
- **Ríos, vegetación, ondas y flotación**: la línea del río en caché, la lista de agua compartida y rehecha solo si cambia, ondas sin trabajo si no hay agua cerca (el océano por altura).
- **Distancia de sombras y LOD por gama** (escritorio con presupuesto adaptativo): 60 / 80 / 100 m y LOD ×2 en Bajo, ×1,5 en Medio. Bajo y Medio ya no arrancan en Lod 1.
- **Agua**: SSR de 12 pasos con la iluminación ligera; nueva opción `lighting_quality` (auto, full, lite).
- **VR y presupuesto adaptativo**: el sesgo de mips ya no depende de la resolución que cambia el presupuesto, así que no hay tirón al cambiar de escala.

### Lightmaps UV2 (fases 0-2 de `PLAN-LIGHTMAPS.md`)
- UV2 automáticas con xatlas («Generar UV de lightmap», vista LM de la Escena, MCP `generate_lightmap_uvs`), lightmapper propio (luz directa, rebote con su filtro y luces Horneadas), `.crbake` v4, atlas en el render (binding 10 del set 1), lote estático al exportar y el player. Fases 3 y 4 a medias.

### Render
- **Vidrio** recortado con la pirámide Hi-Z; **luces puntuales por teselas** de pantalla.
- **Early-Z**: los opacos sin alfa van por una pipeline del G-buffer sin `discard`.
- **Sin trabajo apagado**: sin bloom ni auto-exposición si están apagados, océano sin FFT si no se ve, FSR 1 con cadena LDR corta, sin FXAA encima de TAA, FSR 3 o DLSS, y la copia de vista solo si alguien la pide.
- **Otros**: el G-buffer dibuja el escenario antes que el terreno; parallax con capas limitadas por píxel; LOD de personajes con esqueleto (con atributos y tope de 0,5 px); orden de triángulos para la caché de vértices.
- **Fallos**: el recorte de sombras usa el alfa del color base; las partículas con mezcla alfa del VFX Graph se ordenan; la corteza de la lava ya no pasa a las otras lavas; menos líneas oscuras finas en las aristas de las paredes.

### Texturas
- **BC7** para las imágenes de la UI (si el PSNR ≥ 40 dB), los árboles y las capas del terreno, con caché en `%LOCALAPPDATA%/Cramion/Cache`.

### UI, física y ventana
- **UI**: el clic que cae sobre la UI ya no llega al juego (`UI.pointerOverUi`); `UIEventTrigger`, `Entity:uiScreenRect`, `UIInputField` con cursor, selección y portapapeles, y `UIImage` con `uv_rect` y 9-slice.
- **Física para scripts**: `layerMask`, `sphereCast` y `overlapSphere`. Los MeshCollider grandes se construyen en segundo plano.
- **Ventana**: tamaño exacto y modo «sin bordes» (`borderless`, `window_size`, `monitor_*`, `windowed_max_*`), tope de FPS (`fps_limit`, y el presupuesto adaptativo apunta al menor de `target_fps` y el tope) y Immediate sin vsync cuando no hay Mailbox. El cursor vuelve a su sitio al soltarlo.
- **Editor**: en segundo plano no dibuja la escena; el Bone Socket ya no encoge bajo un padre escalado; la navegación sin Nav Mesh Bounds no escanea las fuentes.

### Vídeo
- **Android** con MediaCodec (archivos y `https://` en Android 9+).
- **FFmpeg opcional** (`CRAMION_WITH_FFMPEG`, apagado por defecto): RTSP, RTMP y DASH; HLS en Android y Linux.

### World Partition y red
- **World Partition**: varias rejillas, Data Layers (también desde scripts: `WorldPartition.setDataLayer`) y dependencias entre celdas, con su UI en el editor. Las escenas y celdas antiguas se siguen leyendo.
- **Red a más de 2 km**: las posiciones viajan absolutas (sector de 1024 m + resto); protocolo versionado a 2.

### Blueprints fase 2
- Construction Script, funciones, macros, Timeline y depuración en vivo (cables, valores y «Vigilar este valor»). Renombrar o mover un Blueprint lleva su `.crgraph` y actualiza las referencias.

### Reproductor
- `<Juego>.exe --run-tests [--junit x.xml]` ejecuta las pruebas `CRAMION_TEST` del juego exportado (solo Windows; código de salida 0-3).

### Cambios a tener en cuenta
- **Red**: el protocolo 2 no es compatible con juegos ni `CramionServer` anteriores (se desconecta con el motivo).
- **UI**: los scripts ya no reciben el clic que cae sobre la UI.
- **Sin vsync** en GPUs sin Mailbox, el juego va sin tope y con tearing salvo que se ponga `fps_limit`.
- **Gama Baja y Media**: las sombras acaban antes (60 y 80 m).
- **Formatos**: `.crgraph` versión 2 si usa algo nuevo; celdas de World Partition v3; `.crbake` v4 con lightmaps.

### Pruebas
- Las 60 suites de pruebas pasan, con las nuevas: `testSharedVector`, `testVariantSharesMesh`, WaterTests (muestreo con y sin caché), MeshTests (gama y LOD, BC7), 19 de lightmaps en Features21Tests, WorldPartitionTests, NetworkTests, Features24ApiTests, VisualScriptRuntimeTests, BlueprintTests, VideoTests y los arreglos de CramionTemplateTests («bloques» y «coches»).
- Arreglado: los argumentos de clang++ de los scripts de C++ en Android mezclaban `/` y `\` en la ruta de `ScriptMain.cpp`.

## 2.4.13

**Novedad sobre la 2.4.11: la Cramion Store (cuentas, assets gratis y un Package Manager en el editor, como el de Unity, con versiones para actualizar o volver atrás, sobre el formato propio `.crwpack`), y el horneado de luz vuelve a ver los objetos Static de los modelos importados.** Con el editor abierto, el renderizador se queda con la malla de cada pieza que dibuja (para no tenerla dos veces en memoria) y en el AssetManager queda una copia vacía; el horneado leía esa copia, así que una ciudad entera marcada Static daba «Nada que hornear… Marca los objetos como Static». Ahora toma la malla de la escena del renderizador: en una casa de 101 piezas Static se pasa de 0 a 2.877.697 triángulos. El horneado también aguanta ciudades enteras (volumen automático que cabe en el tope de sondas, lightmap que crece en vez de fallar, sin cierres por falta de memoria), y las demás herramientas que leían la misma copia vacía (Fracturar, Blueprints, materiales del modelo, reimportar, VFX y colisiones ocultas) vuelven a funcionar.

### Cramion Store: assets gratis con cuenta propia
- **Web** (`docs/store/`, enlazada desde la portada y el manual): catálogo con búsqueda, categorías, orden y paginación; ficha de cada paquete con sus versiones, cambios, dependencias y descarga; registro e inicio de sesión; panel para crear paquetes, subir versiones (arrastrando el `.crwpack`), poner portada, retirar o borrar versiones y cambiar el perfil y la contraseña. Pensada también para el móvil.
- **Administración** (`store/admin.html`): resumen (usuarios, paquetes, versiones, descargas, espacio, disco libre), usuarios (roles user/admin/superadmin, suspender, borrar), paquetes (destacar, ocultar, borrar) y registro de actividad. En el teléfono las tablas pasan a tarjetas.
- **API** (`web-api/cramion_api.py`): solo la biblioteca estándar de Python (SQLite, scrypt, `http.server`); sirve la API en `/api` y la web, así que sustituye al `python -m http.server`. Contraseñas con scrypt, sesiones de 30 días, límite de intentos por IP, subidas por trozos de 8 MiB (Cloudflare corta los cuerpos de más de 100 MB), SHA-256 de cada versión, descargas con `Range` (se reanudan), 2 GB por paquete y 10 GB gratis por cuenta. `test_api.py` la recorre entera; el despliegue está en `web-api/README.md`.
- **Package Manager del editor** (Ventana › Package Manager), como el de Unity: «En el proyecto» y «Cramion Store», búsqueda y categorías, versión a elegir con Instalar / Actualizar a / Bajar a / Reinstalar / Quitar, y las dependencias del manifiesto se instalan solas. Los paquetes van a `Assets/Packages/<nombre>/`, lo instalado queda en `ProjectSettings/Packages.json` y cada versión descargada se guarda (con su contenido extraído) en `Library/PackageCache/`, así que volver a una versión ya usada no descarga nada. Se comprueba el SHA-256 de cada descarga. «+ …» instala un `.crwpack` del disco y abre la exportación; «Servidor de paquetes…» cambia la dirección de la API (para probar uno propio). Los modelos sin importar que traiga un paquete (`.fbx`, `.obj`…) se importan al instalarlo; mientras tanto otra instalación espera y quitar no se deja (si no, el modelo de la versión anterior acababa en la carpeta de la nueva).
- **Exportar un paquete**: Archivo › Exportar carpeta como paquete .crwpack… (identificador, versión, nombre, autor, descripción, dependencias, cambios y compresión rápida/normal/máxima). Lleva los modelos ya importados (`.crdata`, con su UUID), así que las escenas no pierden la referencia al cambiar de versión.
- **MCP**: herramientas `packages` (con `show`, abre la ventana), `package_versions`, `package_install`, `package_remove`, `package_state`, `package_registry` y `package_export`, para que una IA busque, instale, actualice, baje de versión, quite y exporte paquetes con las mismas funciones que la ventana.

### Formato .crwpack y herramienta crwpack
- Contenedor propio: cabecera de 64 bytes, manifiesto JSON sin comprimir (el servidor y la web lo leen sin descomprimir), el contenido de todos los archivos en un solo flujo cortado en bloques de 4 MiB comprimidos cada uno con zstd (o guardados tal cual si no ganan) con su CRC32, e índice con su propio CRC. Comprimir y extraer usan todos los núcleos; los archivos pequeños comparten bloque.
- Rutas con tildes y ñ, archivos vacíos; al extraer se rechazan rutas con `..`, absolutas o con `:`; un bloque dañado se detecta por su CRC.
- `crwpack.exe pack|unpack|list|info|verify` (con `--level fast|normal|max`, `--block-mb`, `-j`), ahora en el zip junto al editor.

### Horneado de luz: los modelos Static no entraban
- **Por qué pasaba**: la primera vez que se dibuja una pieza de un modelo (o una primitiva: cubo, esfera…), `RenderSync` la mueve del AssetManager a la escena del renderizador y el AssetManager se queda con un `ModelData` vacío. El horneado leía esa pieza: 0 triángulos sin ningún motivo en el informe, y el aviso pedía marcar Static aunque ya lo estuviera todo. Pasaba desde que existe el horneado (2.1.0) con cualquier modelo visible; las pruebas no lo veían porque no pasaban por el renderizador.
- **De dónde sale ahora la malla**, por orden: de la escena del renderizador (`RenderSync::partModelData`), de la pieza del AssetManager si aún la tiene y, si no, se relee del disco solo la geometría (una vez por modelo, solo las piezas que faltan y saltándose los bytes de las texturas; se suelta al terminar). No se guarda ninguna copia de las mallas.
- **Informe**: cada malla entra o sale con su motivo. Motivos nuevos: «sin geometría» (no se pudo leer la malla de su modelo, con el consejo de reimportarlo), «transparentes» y «con una malla vacía». El consejo de marcar Static solo sale cuando así entrarían más mallas.
- **Vidrio y agua**: los materiales transparentes ya no tapan la luz, como en las sombras en tiempo real. En la casa de prueba, 114.517 triángulos de cristal dejaban el interior sin sol ni cielo.

### Horneado de ciudades enteras
- **Volumen automático** (si la escena no tiene Light Probe Volume): cubre las mallas y el terreno si caben en 400 × 60 × 400 m; si no, va alrededor de las mallas sin salirse de la escena. De alto empieza en el suelo (antes una torre de más de 60 m lo despegaba). Si con la *Separación automática* pasaría de 200.000 sondas, las separa más (antes fallaba con «demasiadas sondas») y el informe dice el tamaño y la separación.
- **Sondas contadas antes de reservar memoria**: una caja enorme o una separación mínima se rechazan al momento con «demasiadas sondas» (antes podían pedir gigas y cerrar el editor).
- **Sin memoria ya no cierra el editor**: el horneado falla con un mensaje que dice qué bajar.
- **Lightmap de superficie**: los texeles se buscan antes que las sondas, así que si no caben se sabe al momento y no tras minutos de horneado. Si el lightmap se encendió solo (luces horneadas) y no cabe, el texel crece hasta 4 m; con el texel puesto a mano, el error nombra el ajuste. La búsqueda tiene barra de progreso y se puede cancelar.
- **Luz horneada fuera de los volúmenes**: en modo horneado esas luces no se dibujan en tiempo real, y las superficies fuera de los Light Probe Volume se quedaban sin su luz (en la casa de prueba, el tejado y lo alto de las paredes). Ahora el lightmap también cubre lo que alcanza una luz horneada (con el sol horneado, toda la escena), si con ello no pasa de un millón de texeles; si no cabe, se queda como antes y el informe lo dice.
- **Más de 16 volúmenes**: el informe avisa de que los más grandes no entran.
- **Fuera de Play**: en Play no se hornea (el World Partition descarga las celdas lejanas y lo que se mueve no está en su sitio); `bake_lighting` del MCP devuelve el motivo.
- **Terreno por teselas**: una sola reserva para las mallas y todas las teselas (antes cada tesela copiaba todos los triángulos ya juntados).

### Otras herramientas que leían la malla vacía
- **Fracturar** (Destrucción): «No salió ningún trozo» con cualquier objeto visible, primitivas incluidas.
- **Blueprints**: el esqueleto y los huesos de un modelo ya dibujado no aparecían; crear un Blueprint desde un modelo de la escena lo hace con todas sus mallas.
- **Materiales del modelo**: asignar los `.crmat` por pieza (ModelMaterials) a un modelo que ya está en la escena no asignaba ninguno.
- **Reimportar**: los `.crmat` asignados a cada hueco acababan todos en uno.
- **VFX «Position Mesh»**: las partículas salían del origen del efecto en vez de la malla (también en el juego exportado).
- **Trozos de la destrucción**: vuelven a salir con el color, el metálico y la rugosidad del material del modelo.
- **Colisiones y navegación**: un MeshCollider oculto, o en el lote estático del juego exportado, cuya pieza se dibuja en otro objeto se quedaba sin forma. La física y la navegación (editor y juego) piden ahora la malla con `RenderSync::collisionModelData`.

### Cambios a tener en cuenta
- **Vuelve a hornear** las escenas con modelos importados: el `.crbake` anterior se hizo sin ellos (solo terreno y mallas de código).
- **Vidrio**: los interiores detrás de cristaleras salen más claros, porque el vidrio ya no proyecta sombra en el horneado.
- **Luz horneada fuera de los volúmenes**: con luces horneadas el `.crbake` lleva más texeles y el horneado tarda algo más.
- **Navegación en el juego exportado**: los MeshCollider de los objetos del lote estático (Static, activo por defecto al exportar) entran en la malla de navegación que se construye en el juego, como ya pasaba en el editor y en la física.
- **Cramion Store**: el Package Manager usa por defecto `https://cramion.faset.lat/api`; para probar un servidor propio, «+ …» › «Servidor de paquetes…» (http solo a localhost).

### Pruebas
- `Features21Tests`: la pieza de una primitiva y la de un `.crdata` real movidas al renderizador entran desde su escena; sin renderizador se regeneran o se releen del disco una vez, sin los bytes de las texturas y solo las piezas pedidas; con el archivo borrado sale «sin geometría» y no pide Static; el cristal no tapa la luz; malla vacía; Static sin nada útil; volumen automático de una ciudad (tope de sondas, empieza en el suelo, con terreno de 100 m y de 2 km); caja enorme rechazada antes de reservar memoria; sol horneado fuera de los volúmenes; texel automático que crece y texel a mano que falla con su nombre.
- Comprobado con un proyecto real (una casa de 101 piezas y una ciudad de 1.287 piezas a escala ×8) con el `RenderSync` del editor: 2.877.697 triángulos de la casa y 415.317 de la ciudad, iguales a los de sus `.crdata`.
- En el editor, por MCP: la misma escena de la casa hornea 97 mallas y 2.877.697 triángulos en 2,4 s, y en Play se niega. El Package Manager contra una Store local: catálogo, búsqueda y categorías, instalar con su dependencia, bajar a 1.0.0, subir a 1.1.0, volver a 1.2.0 desde la caché sin descargar, versión inexistente, exportar una carpeta e instalarla desde el archivo, quitar, y cambiar de versión mientras se importa un modelo de 2 millones de triángulos.
- `web-api/test_api.py`: registro, sesión, roles, subida por trozos, versiones, descargas con `Range`, retirar y administración.
- `crwpack`: ida y vuelta idéntica (rutas UTF-8, archivos vacíos) y bloques dañados detectados.

## 2.4.11

**Corrección sobre la 2.4.10: al salir de una habitación y volver a entrar ya no se ve más oscura hasta que, en un momento cualquiera, la luz vuelve de golpe; los reflejos de pantalla (SSR) están reescritos; y el trazado de rayos se enciende de verdad en el juego exportado.** La sonda de reflexión que sigue a la cámara (de ella salen los reflejos de respaldo y la luz rebotada de lo que no está en pantalla) se quedaba con la captura de fuera hasta que el jugador se paraba lejos. Ahora sabe qué ve cada cubo, recaptura en cuanto la cámara se va a otra habitación, vuelve al cubo de la habitación sin capturar al regresar, y todos los cambios son fundidos de 0,5 s. La exposición automática ya no oscurece los interiores de día con el ajuste de noche de la 2.4.10. El SSR traza sobre una pirámide de profundidad (como FidelityFX SSSR), lee el mip que corresponde a la rugosidad y ya no usa historial temporal.

### Habitación más oscura al volver a entrar
- **Por qué pasaba**: la sonda de reflexión (un cubo que sigue a la cámara, más el anterior para fundir) solo se recapturaba al pararse a más de 4 m o tras 15 m. Al salir y volver andando, la habitación se iluminaba con la captura de fuera (los reflejos de respaldo y los rayos de la GI de pantalla que salen de ella), y al pararse el jugador cambiaba todo de golpe.
- **Qué ve cada cubo**: al terminar una captura se leen en la CPU sus distancias (32×32 por cara, `ReflectionProbe::distanceToward`). Si la cámara se va a donde el cubo no ve, se recaptura enseguida, sin esperar a que se pare. Se mira una ventana de 5×5 direcciones, así que una persona o un poste delante no cuentan.
- **Vuelta al cubo anterior sin capturar**: el otro cubo se conserva junto con la luz con que se capturó. Si la cámara vuelve a su lado (lo ve y está más de 1 m más cerca, o el actual ya no la ve) y la luz no ha cambiado, se vuelve a él con un fundido, también al entrar por la misma puerta. Para volver a un cubo hace falta que vea la cámara sin margen y con una ventana más estrecha, y no se vuelve atrás junto al sitio donde se cambió: así no va y viene en el canto de una puerta.
- **Pararse de verdad**: la recaptura al pararse pide 0,3 s despacio (al darse la vuelta ya no captura fuera). Hay una recaptura nueva si la cámara se queda quieta entre dos capturas, por ejemplo justo dentro de la puerta.
- **Fundidos**: 0,5 s (antes 0,35 s). La GI de pantalla funde los dos cubos igual que la iluminación (antes cambiaba de golpe), y no hay un rato de solo cielo entre el cubo viejo y el nuevo.
- **Otros**: los cubos se vacían al cambiar de escena (la nueva ya no se ilumina con los de la anterior). Una captura durante la que cambia la luz se repite una vez y no se vuelve a ella. Con `render.probe.MinSeconds` puesta a mano, también esta recaptura respeta ese tiempo.

### Exposición automática en interiores de día
- El ajuste de noche de la 2.4.10 (por encima de +0,75 EV solo se recorre un 25 % de lo que falta) también se aplicaba de día, así que los interiores quedaban más oscuros. Ahora depende de la luz del día: de día se compensa del todo, como en la 2.4.9; de noche, como en la 2.4.10; al atardecer, a medias.

### Reflejos de pantalla (SSR) reescritos
- **Trazado sobre una pirámide de profundidad mínima** (Hi-Z, `ssr_hiz.comp`), como FidelityFX SSSR, de hasta 96 pasos: sin rayas ni huecos en ángulos rasantes.
- **Grosor**: 3 cm + 0,5 % de la distancia, con una prueba de plano que solo puede alejar la superficie. Los objetos finos ya no se ensanchan y no salen aciertos falsos debajo de las mesas.
- **Rugosidad**: la imagen del frame anterior tiene mips, y cada reflejo lee el mip que cubre su cono (GGX). Lo muy rugoso o muy lejano pasa a la sonda de forma suave, igual a cualquier resolución.
- **Sin historial temporal**: un filtro espacial de 3×3 según la profundidad y la normal, solo en lo rugoso (los espejos pasan tal cual). Ya no deja estelas al mover la cámara.
- **Origen del rayo**: sale de la normal geométrica (reconstruida de la profundidad) y se dobla en ángulos rasantes. Los reflejos que miran hacia la cámara se apagan de forma suave.
- **Oclusión especular**: ya no oscurece el SSR, solo el respaldo (sonda o cielo).
- **Imagen anterior**: es solo de la vista principal (con su vista-proyección con jitter). Las capturas de la sonda y la otra vista del editor ya no la pisan.

### Trazado de rayos en el juego exportado
- **No se encendía nunca**: la escena de rayos se construía vacía en la pantalla de carga y no se volvía a hacer. Ahora se programa al instalar cada modelo, y el Player la construye al terminar la carga.
- **Caché de radiancia**: ya no se vacía al rehacer la escena de rayos (sí al cambiar de escena) y envejece por tiempo (6 s), no por frames.
- **Reflejos por rayos**: el filtro temporal reproyecta con la distancia del impacto (el punto reflejado, no la superficie), así que los reflejos ya no se arrastran al mover la cámara.
- **Objetos sin sombra** (`cast_shadows` apagado) ya no proyectan sombra por rayos.

### Otros arreglos
- **Luz volumétrica**: un punto fuera de la cascada de sombras elegida contaba como iluminado, y el sol se colaba unos frames en los interiores al girar la cámara. Ahora usa la cascada siguiente, como la iluminación.
- **Reflejos del agua**: detrás de un árbol o un poste salían estirados y a bandas. Ahora el choque se afina con una búsqueda binaria y solo cuenta si el rayo queda pegado a la superficie.
- **Editor con Escena y Juego a la vez**: el sol y el ambiente se teñían y escalaban dos veces por frame (con intensidad 55, el sol ×55×55). Cada sincronización parte ahora del sol físico (`Scene::physicalSun`).
- **Cielo (IBL)**: las barreras del cubo del cielo incluyen los shaders de cómputo y de rayos que lo leen (antes solo los de la iluminación).

### Cambios a tener en cuenta
- **Trazado de rayos**: con `ray_tracing=1` en una GPU con rayos, el juego exportado usa ahora reflejos y GI por rayos (antes se quedaba sin querer en SSR y GI de pantalla). Para ver el SSR, apaga el trazado de rayos.
- **Exposición**: los interiores de día se ven más claros que en la 2.4.10, como en la 2.4.9.
- **Coste**: el SSR añade la pirámide de profundidad y una copia con mips de la imagen anterior (solo con SSR y sin rayos). La sonda recaptura más al pasar de una habitación a otra; cada captura sigue repartida en una cara cada pocos frames.

### Pruebas
- `CoreTests`: exposición en un interior de día (de día se compensa del todo, de noche se aplica el ajuste de la 2.4.10 y al atardecer queda a medias).

## 2.4.10

**Corrección sobre la 2.4.9: el cambio de escena ya no deja terrenos desplazados ni restos de la escena anterior, el preset «Ultra realista» deja de verse lavado, la VR se ve nítida y con la luz correcta, la exposición automática funciona de noche y el horneado de luz vuelve a funcionar, ahora con luz directa y sombras.** Todos los cambios de escena (abrir, nueva, `Scene.load` en Play, Stop, pestañas de mundo, el juego y el servidor dedicado) pasan por una única secuencia que vacía el terreno, la física, la navegación, el World Partition y la GPU y descarta los trabajos en otros hilos de la escena anterior. «Ultra realista» y «Realista» usan el nuevo tonemapper *AgX Punchy* con aire limpio. En VR cada ojo se dibuja por defecto a la resolución que pide el casco (salvo el tope de VRAM por debajo de 12 GB), con TAA por ojo. De noche la exposición ya no se queda clavada en el máximo y oscurece poco a poco al mirar una luz. El aviso «La escena no tiene mallas estáticas» ya no sale con modelos animados, Static en el padre o terreno sin collider, y cada luz puede hornear su luz directa y sus sombras suaves. (Se llama 2.4.10 y no 2.4.9.1 para que el actualizador, que compara tres números, la ofrezca a quien tiene la 2.4.9.)

### Cambio de escena: terrenos desplazados y restos de la anterior
- **Terreno desplazado tras cambiar de escena**: las teselas del terreno de la escena anterior sobrevivían a la carga y el origen del mundo se ponía a 0 (y luego al del archivo) sin moverlas, así que quedaban desplazadas justo lo que se había movido el origen flotante (por ejemplo 3072 m tras alejarse en Play y pulsar Stop) hasta el siguiente `update` del streamer. Ahora las teselas que se quedan (Stop, deshacer) se recolocan con origen viejo − origen nuevo en doble precisión (`World::clearPersistent(new_origin)`, `World::rebaseOrigin`).
- **Restos de la escena anterior**: ningún cambio de escena vaciaba el streamer de terreno, así que las teselas viejas entraban en la GPU, la física y la malla de navegación. En el juego y el servidor dedicado las teselas viejas seguían ahí cuando se creaban la física y la navegación de la escena nueva, y con `runtime_generation` apagado el terreno del nivel anterior quedaba horneado en la malla de navegación del nuevo.
- **Secuencia única `resetSceneState`** (`ecs/SceneReset.h`): sube la generación de escena (`World::sceneGeneration()`), cierra el World Partition sin restaurar, para la física, vacía la navegación, quita todas las teselas (también las huérfanas), vacía el almacén de terrenos si se pide, saca de la GPU los terrenos y la vegetación (`RenderSync::clearSceneStreaming`) y vacía el mundo con el origen a 0. La usan `openScene`, `newScene`, `Scene.load` en Play, Stop después de un `Scene.load`, el cambio de pestaña de mundo, el Player y el servidor dedicado.
- **Red de seguridad por generación**: `loadScene` vacía el mundo entero y sube la generación; el streamer de terreno, `RenderSync`, la navegación y el World Partition detectan la generación nueva y se vacían solos, y la física descarta los colliders de terreno pendientes de otra escena. Los trabajos en otros hilos (teselas, vegetación, baldosas de navegación, celdas) guardan la generación al lanzarse y tiran su resultado si ya no coincide.
- **Misma rejilla con otra carpeta o tamaño** (por ejemplo tras *Guardar como*, que conserva los UUID): `loadNow` dejaba las teselas viejas vivas, estiradas al tamaño nuevo y con los datos de la carpeta vieja. Ahora suelta las teselas con los ajustes viejos, recoloca las que existen, y `syncGrid` corrige la ruta de datos de cada tesela.
- **Rejillas que ya no existen** se quitan antes de cargar las vivas, también en `loadNow`.
- **`TerrainStore::get`** devuelve los datos que se están guardando en otro hilo en vez de leer un archivo viejo o a medio escribir.
- **Vegetación**: se reinicia el estado de la siembra asíncrona y una siembra terminada de otra escena no se sube.
- **Navegación**: el contador de trabajos en curso perdía trabajos en cada cambio de escena a mitad de construcción; tras varios cambios la malla dejaba de construirse para siempre. Las baldosas llevan una época y los resultados viejos se descartan.
- **Nubes desplazadas tras cargar**: `alignOriginAfterLoad` fija el origen absoluto del renderizador después de desplazarlo (antes acababa en 2·nuevo − viejo).
- **Carpeta compartida entre rejillas**: `createTerrainGridEntity` ya no reutiliza una carpeta que use otra rejilla de la escena y la crea en disco al momento.

### Preset «Ultra realista» lavado
- **Nuevo tonemapper *AgX Punchy*** (índice 4): AgX con un look Punchy suave (potencia 1,25 y saturación 1,2, más suave que el de Blender, que recortaba los verdes) y exposición igualada a ACES (×0,9). *AgX* (índice 3) se dibuja exactamente igual que antes, así que las escenas guardadas con AgX no cambian.
- **Por qué se veía lavado**: AgX base sin look ni compensación de exposición con una auto-exposición pensada para ACES, más un polvo volumétrico denso. Según una simulación en Python de las curvas del shader (no medido en el motor), en sRGB de 8 bits el gris 0,18 pasa de 128 a 101 (ACES: 91) y el gris 0,02 de 37 a 17 (ACES: 11).
- **Aire limpio en el preset**: polvo volumétrico de 0,006 a 0,0008 /m (visibilidad estimada de unos 0,65 km a unos 4,9 km) y niebla de 0,0008 a 0,0002 (velo estimado a 300 m de un 21 % a un 4 %). Los rayos de sol entre los árboles se siguen viendo (anisotropía 0,7).
- **Resto del preset**: contraste 1,1, saturación 1,05, viveza 0,18, bloom 0,03 con umbral 1,0, aberración cromática 0,02, sin distorsión de lente, apertura f/5,6 y nitidez 0,3.
- **«Realista»** también usa *AgX Punchy*, con polvo 0,001, niebla 0,0003 y nitidez 0,25.
- **Grano que levantaba los negros**: se sumaba en lineal y se recortaba en 0, así que en el negro solo sobrevivía la mitad positiva (con `film_grain` 0,03, hasta unos +10/255). Ahora se suma después de la curva sRGB, simétrico y con amplitud 0 en el negro.
- **Nuevo ajuste *Nitidez*** (`sharpen`, 0 a 1): enfoque adaptativo al contraste (tipo AMD CAS) tras el FXAA, en el slot del push constant que estaba libre. Vale 0 por defecto, así que las escenas existentes se ven igual.

### Realidad virtual: resolución baja y luz rara
- **Presupuesto adaptativo forzado en VR**: el casco encendía siempre el presupuesto adaptativo, que podía bajar cada ojo al 50 %. Ahora la VR sigue el ajuste *adaptativo* del usuario (con el refresco del casco como objetivo) y, mientras el casco está activo, la escala de cada ojo no baja de 0,87: el presupuesto baja antes la GI, la oclusión ambiental, los reflejos, la luz volumétrica, las sombras y los LOD. El tope se quita al salir de VR (`FrameBudget::setLevelCap`; el «x/max» del editor y del MCP muestra ese tope).
- **Gama baja empezaba al 67 %**: cada sesión de VR en una GPU de gama baja arrancaba con los ojos al 67 %; ahora arranca en 0,87.
- **Los presets de escritorio encogían los ojos**: nuevo ajuste **«Resolución VR»** (`vr_render_scale`, 0,5 a 1, 1 por defecto) en el panel *Gráficos*, en `Graphics.ini` y en el MCP. Mientras el casco está activo sustituye al preset de calidad de escritorio (en móvil el preset sigue poniendo el máximo).
- **Tope de VRAM**: los píxeles por ojo crecen con la memoria de vídeo (`vrVramScaleCap`): en un ojo de Quest 3, 0,87 con 8 GB, 0,675 con 4 GB (como antes) y sin tope desde 12 GB.
- **Ojos sin antialiasing y paso silencioso a FSR 1**: en VR, con el escalado apagado, FSR 3 o DLSS, cada ojo usa ahora TAA a resolución nativa con el enfoque RCAS. FSR 1 solo se usa si se elige. En escritorio no cambia nada.
- **Sesgo de mips al escalar**: al dibujar por debajo de la resolución de salida las texturas reciben un sesgo de log2(interna / salida), entre −1 y 0 (la mitad con FSR 1, para que no parpadeen). También afecta al escritorio con un escalador por debajo del 100 %.
- **Sonda de reflexión congelada en VR**: ya no se volvía a capturar con el casco, así que se quedaban los reflejos de antes de entrar (por ejemplo los de día por la noche). Ahora se captura en el primer ojo, mide la distancia desde la cabeza y cada cara ajusta sus sombras a su propia cámara.
- **Efectos de pantalla en VR**: destello de lente, viñeta y rayos de sol en espacio de pantalla se apagan con el casco (no casan entre los dos ojos). La luz volumétrica sigue, porque se traza en el mundo.
- **GI dinámica dos veces por frame**: las sondas de GI dinámica se actualizan una vez por frame de VR, no una por ojo; los dos ojos leen los mismos datos y el coste ya no se duplica.
- **Registro**: al cambiar los ajustes de VR la consola muestra una línea `[VR] Ojo ...` con la resolución de cada ojo, la escala y si usa TAA o FSR 1.

### Exposición automática de noche
- **Noche clavada en `max_ev`**: hasta +0,75 EV la exposición compensa del todo, como antes; por encima solo recorre un 25 % de lo que falta. Con luz de luna (en histogramas de prueba) queda en unos +1,59 EV en vez de quedarse en el tope.
- **Luces que oscurecen poco a poco**: una zona iluminada por una farola oscurece la imagen de forma gradual según crece (antes no cambiaba nada hasta que ocupaba un tercio de la pantalla y luego caía de golpe). Una bombilla brillante a la vista baja la exposición, pero nunca por debajo del nivel de día.
- **Medición**: la ventana del histograma pasa a 35–96 % (antes 50–92 %) y el peso del centro de la pantalla a 1–2× (antes 1–3×), así que una luz que pasa del borde al centro bombea menos.
- **Estabilidad**: zona muerta de 0,05 EV, tope de 4 EV por segundo (un cambio grande tarda alrededor de 1,5 s) y una protección que reinicia el estado si se vuelve NaN o infinito.
- **Cortes de cámara**: `invalidateHistory()` (cambio de vista, corte de cinemática, carga de escena) salta directo a la exposición nueva en vez de fundir. Los desplazamientos del origen flotante y los cambios de tamaño no lo hacen.
- **VR**: se miden los dos ojos y los dos usan siempre la misma exposición.
- **Editor**: con Escena y Juego visibles a la vez, la vista oculta ya no avanza el reloj del frame, así que la adaptación, las nubes y el tiempo van a velocidad real, como en el Player.
- **Valores por defecto**: `min_ev`/`max_ev` pasan a −4/+2 (antes −2/+1,4); «Ultra realista» usa `min_ev` −5 (`max_ev` sigue en 2,5).

### Horneado de luz: «La escena no tiene mallas estáticas» y luz directa horneada
- **Por qué decía que no había mallas estáticas**: el aviso salía siempre que el horneado reunía cero triángulos, y cuatro filtros lo tiraban todo: los modelos con alguna animación (la mayoría de FBX y GLB) se descartaban enteros; Static en el padre no contaba para los hijos (marcar la raíz de un modelo o prefab no horneaba nada); un solo objeto Static en la escena, aunque estuviera desactivado, excluía todas las demás mallas; y el terreno solo entraba si ya tenía su collider de física.
- **Arreglado**: Static se hereda de cualquier padre; los modelos animados se hornean en su pose de reposo (un Animator que reproduce solo excluye mallas que no sean Static); la regla de «solo Static» cuenta solo mallas que se pueden hornear y, si no hay ninguna marcada, se hornea todo lo que no se mueve; un Rigidbody dinámico solo excluye si el objeto no es Static (Static gana, con aviso); el terreno y las teselas de `TerrainGrid` se leen de su mapa de alturas, sin collider (hasta unos 400 000 triángulos); se usan los colores de los materiales sobrescritos (`.crmat`); y las luces se leen de la escena, no de la lista del renderizador, que solo guarda las más cercanas a la cámara.
- **Informe en español**: cada horneado explica qué entró y por qué no entró el resto. El aviso «Nada que hornear» muestra su primera línea; el informe completo sale en la ventana de Iluminación y en `lighting_state` del MCP (`gather_report` y `last_error`, que antes volvía vacío).
- **Modo de horneado por luz**: cada Light tiene **«Modo (horneado)»**: *Mixta* (por defecto: luz y sombras en tiempo real y rebote horneado, como antes), *Horneada* (luz directa, sombras suaves y rebote horneados; en modo Horneada la luz deja de dibujarse en tiempo real y no tiene mapa de sombras) y *Solo tiempo real* (el horneado la ignora). El sol toma el modo de la Directional Light, o de un nuevo ajuste *Sol* en la ventana de Iluminación si no hay ninguna.
- **Luz directa y sombras horneadas**: se guardan en las sondas y en el lightmap de superficie en espacio de mundo; si hay alguna luz horneada y ese lightmap está apagado, se enciende solo a 0,5 m. La penumbra sale del radio de cada luz. Si el sol está horneado, `lighting.frag` deja de sumar el sol en tiempo real, pero solo mientras la hora del día no lo mueva más de 2°; después vuelve a tiempo real y la ventana avisa de que hay que volver a hornear.
- **Formato**: `.crbake` versión 3 (los de la versión 2 se siguen leyendo). En tiempo real, o sin nada horneado, se ve exactamente igual que antes.
- **MCP**: `bake_lighting` acepta `sun_mode`, `surface_texel` y `direct_samples`.
- **Límites**: no hay lightmaps con UV2, así que la nitidez de las sombras horneadas es la de la celda del lightmap de superficie (0,5 m por defecto; 0,25 m da sombras más finas, más lento y con más memoria). Los objetos que se mueven reciben la luz horneada por las sondas pero no proyectan sombra de ella, y un sol horneado no da sombra a los objetos dinámicos (deja el sol en *Mixta* en exteriores). Si el sol se mueve más de 2° hay que volver a hornear. Las pasadas transparentes y *forward* siguen sumando el sol horneado. Las texturas solo oscurecen el color con un factor fijo (0,6).

### Cambios incompatibles y migración
- **Presets ya aplicados**: una escena guarda los valores, no el preset. Las escenas que ya usaban «Ultra realista» o «Realista» tienen que **volver a aplicar el preset** para verse con el aspecto nuevo.
- **Grano**: en las escenas con `film_grain` mayor que 0, los negros dejan de levantarse (cambio visible a propósito).
- **Abrir una escena con el JSON roto**: el mundo ya se ha vaciado, así que el editor queda con una escena nueva sin ruta (para que Guardar no pise la anterior). Un archivo que no existe deja la escena abierta como estaba.
- **`openScene` y `newScene` durante Play** salen de Play primero.
- **Teselas esculpidas sin guardar**: al cambiar de escena en el editor ya no se guardan solas; se descartan si se eligió no guardar. En Play y al cambiar de pestaña se quedan en memoria.
- **VR sin presupuesto por defecto**: con *adaptativo* apagado la VR va sin presupuesto, así que una GPU floja puede no llegar al refresco del casco. En VR los ojos usan siempre TAA, aunque el escalado esté apagado. Cuando el presupuesto cambia la escala, los samplers también se rehacen (espera a la GPU).
- **Exposición**: las escenas que guardaron `max_ev` 1,4 conservan ese tope, así que de noche siguen en ×2,64 (pero las luces oscurecen mucho antes). Los interiores oscuros de día que llegaban a +0,75 a +1,4 EV quedan hasta unos 0,5 EV más oscuros (+1,4 pasa a unos +0,91).
- **Horneado**: las escenas que antes horneaban siguen horneando igual (las luces empiezan en *Mixta*), pero ahora entran también las mallas animadas, los hijos de un padre Static y el terreno, así que el resultado puede cambiar al volver a hornear. Si cambias el modo de una luz después de hornear, vuelve a hornear.

### Pruebas
- Cambio de escena: nuevo ejecutable `CramionSceneChangeTests` (`SceneChangeTests.cpp`): recolocación de teselas al recargar con otro origen y al parar Play, `loadScene` sin raíces transitorias, cambio de A a B con cargas a medias y origen desplazado (10 km), `loadNow` sin pasar por `update`, misma rejilla con otra carpeta y tamaño, física sin el suelo de A, World Partition con lecturas de A en marcha y navegación con 12 cambios de escena a mitad de construcción.
- Post-proceso: `CoreTests` comprueba que «Ultra realista» usa *AgX Punchy*, polvo ≤ 0,001, niebla ≤ 0,0005 y nitidez > 0.
- VR, exposición y horneado: `CoreTests` (`testAutoExposureMetering`: día sin cambios, noche que no se clava en el tope, farola que oscurece de forma suave y en un solo sentido, bombilla que baja sin pasar del nivel de día, histograma vacío, NaN/infinito, reinicio, zona muerta y tope de EV por segundo), `MeshTests` (`testVrResolution`) y `Features21Tests` (`testBakeGather`: cubo Static, hijo de una raíz Static, terreno Static desde su mapa de alturas, reglas del Rigidbody, horneado vacío con su motivo y modos de luz; `testBakedDirect`: suelo al sol, suelo bajo un tejado en sombra y lectura del `.crbake` v3). Resultados: Core 76 comprobaciones (incluye la exposición), Mesh 111 (resolución VR) y Features21 62 (horneado); todas sin fallos.
- Resultados: SceneChangeTests 63 comprobaciones, Core 76, Terreno 126, World Partition 37, Física 128, Navegación 44, Prefabs 21, Blueprints 56, Visual Scripting 61, Shaders 17, Scripting 26 y scripts de C++ 66; todas sin fallos.

### Nuevo: reproductor de vídeo (VideoPlayer)
- **Componente `VideoPlayer`** (*Reproductor de video*, categoría Video), como el de Unity: fuente Clip (archivo de Assets: `.mp4 .m4v .mov .webm .mkv .avi .wmv`) o URL (https, o http solo a este PC; HLS `.m3u8` en Windows); reproducir al empezar, esperar al primer frame, bucle, saltar frames, velocidad 0,1-4, empezar en / fin (bucle de una sección) y reloj de audio, de juego o sin escalar.
- **Salidas de imagen**: Material Override (emisión, color o ambas, por hueco, con intensidad; también en modelos sin `.crmat` propio), Render Texture (`.crrt`: cualquier material o UI Image que la use), plano lejano o cercano de la vista del juego con opacidad, y solo para scripts. Modos de proporción Stretch, FitInside, FitOutside, FitHorizontally, FitVertically y NoScaling.
- **Audio por el motor**: Direct (3D desde el objeto), AudioSource (cada pista por una o varias Audio Source con sus efectos, oclusión y reverberación; el clip propio de la fuente se calla mientras tanto), para scripts o ninguno. Varias pistas con volumen y silencio por pista.
- **Editor**: arrastrar un vídeo a la Escena crea una *Pantalla de vídeo* (plano con la proporción del vídeo, emisión y sonido 3D, un solo deshacer); a la Jerarquía añade o reutiliza el VideoPlayer; a un campo del Inspector lo asigna; a un hueco de textura de un material crea una Render Texture de vídeo y su VideoPlayer. Pegar una URL `https://` en la Escena crea una pantalla con esa URL. Nuevo filtro *Vídeo* en el navegador, miniatura con la duración, datos al pasar el ratón, doble clic = ventana de vista previa y clic derecho *Volver a leer*. Mover un vídeo de carpeta actualiza los VideoPlayer de la escena abierta.
- **Importación al abrir el proyecto** (nunca al abrir una escena): los vídeos sin cache o cambiados se leen en 1-2 hilos y se guardan en `Library/Cache/Video/<hash>.json|.png`; la barra de estado muestra «Leyendo vídeos n/m».
- **Inspector del VideoPlayer**: vista previa sin Play (audio en 2D) y la imagen del juego en Play, reproducir, pausa, parar, frame a frame y barra de tiempo, *Probar URL* (en otro hilo, con el motivo exacto si no se puede), tabla de pistas con volumen, silencio, fuentes y *+ Crear fuente hija*, y estadísticas (hardware o software, códec, frames perdidos, búfer).
- **Ciclo de vida**: el vídeo arranca después del audio y se para siempre antes (suelta sus voces de stream) al parar Play, con `Scene.load`, al cambiar de escena (`SceneResetTargets::video`), al cerrar el proyecto y al cerrar el juego. Pausar el editor congela imagen y sonido; al dar Play se para la vista previa.
- **Exportar**: `PackInput::level` da un nivel de zstd por archivo (0 = el del paquete); los vídeos van a nivel 1. El formato `.crpack` no cambia y los paquetes anteriores se siguen leyendo.
- **Juego y servidor**: el Player registra, arranca, actualiza y para el vídeo; el servidor dedicado solo registra el componente (carga escenas con VideoPlayer sin decodificar). En Android el componente se carga pero aún no reproduce.
- **Documentación**: página nueva *Vídeo* en el manual y apartados en *Audio*, *Render y rendimiento* y *Novedades*.

## 2.4.9

**Blueprints de actor, cliente WebSocket, hierba realista y un mundo que se carga en otros hilos.** Los prefabs pasan a ser Blueprints con su propio editor de nodos al estilo de Unreal y 56 nodos nuevos; los scripts hablan con servidores por WebSocket (`ws://` y `wss://`) en Windows, Linux y Android; la hierba y los árboles se ven con volumen; y el terreno, la física, la navegación y el World Partition leen, preparan y suben lo que entra en otros hilos con un presupuesto de milisegundos por frame. Además, se corrigen los siete fallos del informe de fallos y una larga lista de fallos de render, de escenas y del editor. (La 2.4.7 y la 2.4.8 no se publicaron.)

### Blueprints de actor
- **Un Blueprint es un `.crprefab` con un bloque `"blueprint"`** (padre, grafo, descripción, categoría, tick) y un `.crgraph` al lado. Se crea desde un modelo, desde un prefab o vacío, y un prefab existente se puede convertir.
- **Pestaña Blueprint** con los paneles Componentes (con glifos de hueso, Blueprint y malla), Mi Blueprint, Detalles, Ventana gráfica, Event Graph y Resultados de compilación. Insignia «BP» en el navegador del proyecto.
- **Doble clic en un modelo** abre el modal *Nuevo Blueprint de actor*, con la opción *Solo ponerlo en la escena*.
- Ctrl+S guarda el Blueprint y Ctrl+Z/Y van al grafo cuando está enfocado. Antes de Play se compilan y guardan los Blueprints con cambios. Las variables expuestas salen en el Inspector.
- **Huesos sin RenderSync**: el esqueleto se enlaza y sus huesos se crean como objetos desde el núcleo (`bindSkeleton`, `createBoneEntities`); `BoneSocket` puede apuntar a un objeto hueso.
- `Prefab.cpp` conserva las claves que no conoce, así que un prefab normal se escribe igual que antes.

### Editor de nodos estilo Unreal
- **Lienzo nuevo**: nodos compactos, de variable y reroute, pin de ejecución en pentágono, cables seleccionables (doble clic crea un reroute, Alt+clic corta, Ctrl+arrastrar mueve los enlaces), minimapa (M), comentario de la selección (C), enderezar (Q), alinear (Mayús+WASD), teclas de nodo (B/S/D/N/O/G/1-4) con clic, y **snap a la rejilla mientras se arrastra** (de 16 en 16, como Unreal; con Alt se mueve libre).
- **Arrastrar desde Componentes al Event Graph**: la raíz crea **Self** y cualquier otro objeto crea un nodo con su nombre que guarda la **ruta desde la raíz** (`Cuerpo/Mano/Arma`, `Hueso[2]` si hay hermanos con el mismo nombre), así cada instancia encuentra su propio objeto. Con **Ctrl**, un menú con sus componentes crea **Get Component** ya conectado. También desde la Jerarquía.
- **Búsqueda sensible al contexto** según el tipo del pin arrastrado; conversión automática al conectar tipos distintos; nodos desactivados, avisos y burbujas.
- **Estado por documento, deshacer y Compilar (F7)**. El editor ya no guarda solo. El editor de `.crgraph` suelto usa el mismo componente.
- Nodos de la API tipados según lo que devuelve cada función. Al recargar se descarta el estado de los nodos que cambiaron.
- **56 nodos nuevos**: Switch on Int/String, For Loop/For Each with Break, MultiGate, Retriggerable Delay, Is Valid, Select; FInterp/VInterp To, Nearly Equal, In Range, Wrap, Sign, Frac, Asin, Acos, Atan, Exp, Log, grados↔radianes, Random Bool; conversiones entero↔decimal y booleano a entero; Format Text, Substring, Replace, Split, To Upper/Lower, Trim, Starts/Ends With, Is Empty; Make Array, Add, Get, Length, Contains, Find, Remove Index, Clear; Get Owner, Get/Has/Add/Remove Component; Line Trace, Break Hit Result; Rotate Vector, Get Unit Direction, Distance 2D; On WebSocket.

### Cliente WebSocket
- **`WebSocket.connect`, `send`, `sendBinary`, `sendJson`, `close`, `on`, `off`, `state`, `info`, `list`...** y `Base64.encode`/`decode` desde los scripts. En C++, `WsClient` (`sdk/cramion/WsClient.h`) con `attach(nombre)`. En Visual Scripting, el nodo *On WebSocket*.
- Windows usa WinHTTP; Linux y Android, un motor RFC 6455 propio sobre TCP, con OpenSSL en Linux (`CRAMION_WITH_OPENSSL`) y `SSLSocket` por JNI en Android.
- **Seguro por defecto**: `wss://` exige TLS y certificado válido; `ws://` sin cifrar solo a este PC salvo con `net.WsInsecure`.
- Reconexión con espera creciente, heartbeat opcional, límites de tamaño de mensaje y de cola, y cierre limpio al salir del editor, del juego y del servidor.
- Las conexiones con nombre sobreviven a `Scene.load`; las que no tienen nombre se cierran.

### Hierba y árboles realistas
- **Hierba con volumen**: normal redondeada por píxel y orientada a la cámara (adiós al aspecto de cartón), dos rejillas y tres distancias, ancho mínimo de unos 3/4 de píxel y desvanecido al final en vez de corte seco.
- **Nuevo modelo de sombreado de hierba**: difuso envolvente, brillo de un lóbulo y translucidez fina; auto-sombra y oclusión dentro del césped; nervio central, bordes más oscuros, vetas y giro de la hoja con el viento.
- **El suelo bajo la hierba** toma el color del césped y se apaga con las briznas (antes se veía un cuadrado con más hierba lejos y un círculo oscuro cerca).
- **Cantidad según el hardware**: densidad ×0,35 en Bajo, ×0,6 en Medio, ×1 en Alto y ×1,6 en Ultra, con distancias y tramos propios.
- **Nuevos valores por defecto**: densidad 500 (antes 70), anchura 0,007 (antes 0,028), altura 0,35 (antes 0,45), detalle 12 m (antes 22). Máximo del editor: densidad 2000.
- **Árboles**: la cara de cada hoja se decide en la GPU, hojas mate con inclinación propia en el normal map, normal que sigue al temblor, auto-sombra de la copa, variación de color por zonas, borde con ruido y sombras cercanas con la malla de detalle en Alto y Ultra.

### Streaming en otros hilos
- **Jobs con prioridades** (alta, normal y de fondo), un grupo aparte para el disco, cancelación y presupuesto por frame.
- **Teselas del terreno** leídas en el hilo de disco y cosidas en un hilo trabajador; el hilo principal solo las integra con un presupuesto de ms. Al soltar una tesela se guarda en segundo plano.
- **Física**: el collider del terreno se hace en segundo plano (el viejo se queda hasta que llega el nuevo) y `MeshCollider` carga el modelo en diferido.
- **Navegación**: los triángulos del terreno se sacan de una foto inmutable en los hilos de navegación.
- **GPU**: los terrenos se preparan en otro hilo, las subidas tienen un tope por frame, la hierba usa un pool de bloques compartidos, las capas se leen en segundo plano y la vegetación se sube sin parar la GPU.
- **World Partition**: las celdas se leen y se parsean en otros hilos, se recrean con un presupuesto por frame y se escriben en el hilo de disco.
- **Servidor dedicado**: carga alrededor de cada jugador y del punto de aparición (el del `CharacterController` o la etiqueta «Player»), no alrededor de (0,0,0).
- **Informe de frames lentos** con una sección de streaming (teselas leyendo, preparando GPU, adoptadas, MB subidos, jobs en cola), en el editor y en el Player con `CRAMION_PERF_LOG=1`.

### Texturas
- **Filtrado anisotrópico y sesgo de mips** en *Gráficos > Texturas*: Automático (4x/8x/16x/16x según el nivel), apagado, 2x, 4x, 8x o 16x, y un sesgo de −1 a 2. Las opciones que la GPU no admite salen desactivadas. Se aplica al momento.
- Desde un script: `Graphics.setTextureQuality`, `setTextureFiltering`, `setTextureLodBias` y sus lecturas. También en el MCP.

### Fallos del informe corregidos
- **Pruebas con `co_await`** que pasaban sin ejecutarse: ahora se ejecutan, y una corrutina que no llega a empezar cuenta como fallida.
- **MCP con origen flotante**: las posiciones son locales y lo dicen; `absolute: true` en `create_entity`, `modify_entity` y `ground_height`, y el origen sale en las respuestas.
- **Editor sin foco**: ya no baja a 10 FPS durante Play. Aviso en la consola si la física pierde tiempo, y `Physics.simulatedTime` para los scripts.
- **Recarga en caliente con corrutinas vivas**: aviso una vez por Play y las pruebas a medias se cierran como fallidas.
- **Sonda de reflexión** más barata: intervalo entre caras, tiempo mínimo y distancia de dibujo según el nivel de la GPU; sin hierba en la captura.
- **Consola en modo edición**: `Scene.destroy` y `Entity:destroy` borran, `e.parent` se puede escribir, `Entity::setParent` en el SDK y lo hecho desde la consola se puede deshacer.
- **Compilar desde GitHub**: sin `assets/` se compila sin icono (con un aviso) y el README explica el compilador, los módulos y los iconos.

### Render
- La niebla con densidad 0 ya no da NaN; las nubes se ven bien desde dentro y por encima de la capa.
- Normales correctas con escala negativa; vectores de velocidad sin inf/NaN (también para FSR y DLSS).
- Sin costura de luz entre trozos del terreno ni escalón entre teselas al esculpir (el pincel cruza teselas y deja un solo deshacer).
- Ya no se cierra el editor cuando se acaban los descriptores del terreno: los pools crecen bajo demanda.
- Al mover el origen flotante se mueven también las matrices del frame anterior, las sondas y la oclusión del cielo.
- Sincronización de la swapchain y de la historia SSR corregida; cascadas de sombra correctas con cámara ortográfica.
- Con más de 16 masas de agua se usan las más cercanas.

### Escenas, prefabs y editor
- **Pausa** que destruía personajes y ragdolls; *Pausa* sin Play entra en Play ya pausado.
- **`Scene.load` en Play** cierra el World Partition, las multitudes y la iluminación del nivel anterior y abre las del nuevo.
- **Iluminación horneada**: una escena nueva descarta sondas y lightmap, y el horneado solo se aplica a su escena.
- **Duplicar, pegar e instanciar** reasignan las referencias entre entidades a las copias, sin UUID repetidos.
- **World Partition** con origen flotante: las celdas se calculan con la posición absoluta y las celdas guardan el origen (cabecera v2; la v1 se sigue leyendo). El Static Batching solo agrupa lo que no se descarga.
- Rutas con caracteres fuera de ANSI; *Combinar mallas* sin punteros colgando; reimportar no rehace las instancias de Blueprint.
- **Interfaz**: el cambio de tipo de área funciona a la primera e intercambia las áreas si hace falta, y se corrigen los IDs de ImGui repetidos (pestañas, Inspector, rigging, scripts, Blueprint, cinemáticas, rejilla de terreno, animador).
- **Espacios de trabajo**: al volver a la escena desde un Visual Script, un prefab o un Blueprint, cada área conserva el editor que tenías delante (por ejemplo Proyecto); antes lo cambiaba el foco de las ventanas que reaparecían. Las ventanas compartidas ya no se desacoplan de los otros espacios y la elección de cada área se recupera al reiniciar el editor.
- Física: un cuerpo dinámico rehecho en Play conserva su velocidad, *Paso* avanza los ragdolls y el personaje ya no se mueve dos veces al desplazar el origen.
- Scripts de C++: ids de callback que ya no chocan a partir del proceso 512, `onDestroy` con el objeto aún válido, y JSON con UTF-8 inválido que ya no lanza.

### Cambios a tener en cuenta
- Las pruebas con `co_await` que pasaban en falso pueden fallar ahora.
- La recarga en caliente no conserva las corrutinas: relánzalas en `onAfterReload`. Las escuchas WebSocket de C++ se pierden: usa `WsClient::attach(nombre)`.
- El SDK de C++ cambia: los scripts se recompilan solos.
- Las escenas con la hierba de fábrica sin tocar (0,028 / 70) se dibujan con los valores nuevos (0,007 / 500).
- El editor de Visual Script ya no guarda solo y el doble clic en un modelo abre el modal de Blueprint.
- En Linux, `wss://` necesita `libssl-dev`.
- Compilación: `CMAKE_CXX_SCAN_FOR_MODULES OFF`.

### CVars nuevas
- Streaming: `stream.AsyncTerrain`, `stream.MainBudgetMs`, `stream.MaxInFlight`, `stream.IoThreads`, `stream.UploadMBPerFrame`.
- Render: `render.terrain.AsyncUpload`, `AsyncPrepares`, `GrassPool`, `AsyncLayers`; `render.foliage.AsyncUpload`; `render.rt.AsyncTerrain`; `render.probe.FaceInterval`, `MinSeconds`, `DrawDistance`, `Terrain`.
- Física y navegación: `physics.AsyncTerrain`, `AsyncTerrainBudgetMs`, `AsyncTerrainMaxWaitFrames`, `DeferMeshLoad`, `DeferMeshMaxFrames`; `nav.AsyncTerrainGather`.
- World Partition: `wp.AsyncCells`, `wp.RestoreBudgetMs`, `wp.MaxIoInFlight`.
- Rendimiento: `perf.SlowFrameMs`.
- WebSocket: `net.WsInsecure`, `net.WsMaxConnections`, `net.WsMaxMessageKB`, `net.WsMaxEventsPerFrame`, `net.WsLog`.

### Pruebas
- WebSocket: protocolo RFC 6455 (`WsProtocolTests`), cliente contra un servidor de prueba local (`WebSocketTests`, `WsTestServer`) y la API de scripts (`WebSocketApiTests`).
- Blueprints: nuevas pruebas en `BlueprintTests`, y más pruebas del intérprete de Visual Script en `VisualScriptRuntimeTests`.
- Editor: autotest de la pestaña Blueprint (pasos 630 a 634).

## 2.4.6

**Mundos de 12 a 16 km que nunca están enteros en memoria.** El terreno se reparte en teselas que se leen de disco solo alrededor de cada jugador, los mapas de alturas de World Machine, Gaea, Unity o Unreal se importan directamente, y el World Partition guarda en disco lo que descarga. El juego y el servidor dedicado cargan solo la zona de cada jugador: lo que pedía un MMO.

### Terreno grande por teselas
- **Nuevo componente `TerrainGrid`** (*GameObject > Terreno grande (teselas)*): un mundo de **12 × 12 km** por defecto (8 × 8 teselas de 1536 m con 1025 × 1025 alturas, **1,5 m por vértice**). Cada tesela es un archivo `tile_X_Z.crterrain` y comparte con sus vecinas los vértices del borde: **sin grietas**.
- **Carga por zonas en otros hilos**: solo están en memoria las teselas a la *Distancia de carga* de una `StreamingSource` (el jugador) o de la cámara. Se leen de disco en segundo plano, entran unas pocas por frame y las lejanas se sueltan (con histéresis). Antes de empezar la partida se carga la tesela del jugador para que no caiga al vacío.
- **También en el editor**: solo se cargan las teselas cerca de la cámara, así que un mundo de 144 km² se edita en un PC normal. Esculpir y pintar funcionan en cada tesela; al terminar el trazo, el borde pasa a las vecinas. Lo esculpido se guarda al soltar la tesela o al guardar la escena.
- Cada tesela cargada es un `Terrain` normal (render, física, hierba, vegetación, navegación) que no se guarda en la escena ni sale en la Jerarquía; las capas, la hierba, las sombras y la colisión se ponen una vez en el Terreno grande.
- **Juego y servidor dedicado**: el servidor carga las teselas (y su colisión) alrededor de todos los jugadores conectados.
- El Inspector dice el tamaño del mundo, los metros por vértice, lo que ocupa en disco y lo que hay cargado ahora.

### Importar mapas de alturas
- **RAW/R16 de 16 bits** (el de Unity, Unreal, World Machine y Gaea), **R32** (float; se normaliza si no está en 0..1) y **PNG de 16 bits** (o de 8 bits).
- A las teselas de un Terreno grande, en segundo plano con barra de progreso y *Cancelar*, o a un terreno normal (con deshacer). Muestreo **bicúbico**: un mapa pequeño se amplía suave, sin escalones, y los bordes de las teselas salen idénticos. *Voltear en Z* y *Pintar roca en las pendientes*.
- **Convertir en Terreno grande**: un terreno de la escena (el continente del Generador, por ejemplo) pasa a las teselas ampliado al tamaño del mundo.

### World Partition en disco
- **Lo descargado va a disco, no a memoria**: cada celda descargada se escribe en la caché de la sesión (en el temporal del sistema, que se borra al terminar) y al volver se lee en otro hilo y se recrea por trozos (*Objetos por frame*, sin tirones).
- **Celdas en disco** (nueva opción del `WorldPartition`): al guardar la escena, los objetos que se descargan van a `<escena>.cells/cell_X_Z.crcell`, un archivo por celda, y no a la escena. **El juego y el servidor solo leen las celdas cercanas a cada jugador**; las lejanas nunca entran en memoria. El editor las carga todas al abrir la escena (se ve y se edita entera). Se exportan con el juego.
- El Inspector del World Partition muestra lo guardado en disco y en memoria y las celdas que se están leyendo.

### Rendimiento
- **Texturas de las capas compartidas**: los terrenos con las mismas capas (las teselas) comparten las texturas en la GPU. Antes cada terreno leía y subía las suyas: con 25 teselas habrían sido varios GB de VRAM.
- **Quitar un terreno ya no para la GPU**: se borra unos frames después, cuando ningún frame en vuelo lo usa (antes, un `waitIdle` por terreno). Caben hasta 160 terrenos a la vez (antes 16).
- **Deshacer y parar Play no vuelven a subir los terrenos**: el render los reconoce por su UUID y las teselas sobreviven a rehacer la escena.

### Pruebas
- Terreno: leer un RAW de 16 bits, repartirlo en teselas con los bordes y la esquina idénticos, cargar solo la tesela de la cámara, que las teselas no se guarden en la escena ni se recreen al deshacer, coser el borde esculpido y guardarlo al soltar la tesela.
- World Partition: lo descargado va a disco y vuelve con el mismo UUID; celdas en disco de la escena (escribir, registrar sin leer, leer al acercarse, todo de vuelta al parar).

## 2.4.5

**Interfaz como Blender, texturas comprimidas como Unity y escenas grandes que abren sin congelarse.** El editor estrena el aspecto y la distribución de Blender; las texturas se comprimen a BC7 al abrir el proyecto (cuatro veces menos memoria de vídeo, a la vista igual) y una casa con cientos de texturas de 4K ya no deja el editor un minuto colgado ni lo cierra por falta de memoria. Además: pueblos y ciudades medievales, casas con interior, terreno que se aplana bajo los edificios, splines, interfaz completa, World Partition con HLOD y carga en hilos, netcode con servidor dedicado y chat de voz, multitudes, accesibilidad, mods, informe de cierres, el código fuente abierto y Linux.

### Editor con la interfaz de Blender
- **Tema de Blender 4** («Blender Dark»): áreas grises separadas por huecos oscuros, campos y botones redondeados en gris medio, y el **azul de Blender** para lo seleccionado (selección de la Jerarquía como el Outliner, pestaña con foco, deslizadores, botón principal). El rojo queda para los errores y el naranja de Blender para avisos, Play y el objeto activo. Ejes X/Y/Z con los colores de Blender.
- **Distribución del espacio «Layout»**: la Escena grande en el centro; a la derecha la Jerarquía (Outliner) arriba y el Inspector (Propiedades) debajo; abajo, bajo la Escena, Proyecto y Consola (donde Blender pone la línea de tiempo). Se aplica sola la primera vez; *Restablecer diseño* vuelve a ella. La pestaña de prefabs usa la misma.
- **Barra de estado abajo** (como la de Blender): el objeto activo y cuántos más hay seleccionados, Play/Pausa, el número de objetos, los FPS, el tiempo de GPU y la versión. Mientras se importan texturas, el progreso.
- Barra de pestañas de los espacios de trabajo como la de Blender (la activa con el gris de las áreas).
- **Botones de Play rehechos**: Play, Pausa, Paso, *Play on VR* y el desplegable de Play tienen el mismo alto, el mismo estilo y un margen dentro de la barra de título (antes iban pegados a los bordes y parecían cortados). *Play on VR* tiene sitio para *Conectando...* y no cambia de tamaño.
- **Arrastrar en la Jerarquía sin perder la selección** (como Unity): arrastrar un objeto que no está seleccionado mueve solo ese y la selección no cambia, así que se puede soltar en un campo del Inspector del objeto seleccionado. Un clic selecciona al soltar el botón, si no se arrastró.
- **10 FPS en segundo plano**: con el editor minimizado o con otra aplicación delante, el editor baja a 10 FPS y deja de gastar GPU y CPU. No se limita jugando con el casco (*Play on VR*), en el modo cine (MCP) ni en las pruebas automáticas.

### Texturas comprimidas (como Unity)
- **Compresión BC7 al importar**: las imágenes (PNG, JPG, TGA, BMP, TIF, PSD) se comprimen a BC7 con todos sus mipmaps, el formato «High Quality» de Unity. Una textura de 4K pasa de **85 a 21 MB** de VRAM y de RAM, y a la vista es igual (46 dB de PSNR en las pruebas). También las texturas que el motor junta de varios mapas (rugosidad, metal, oclusión, cavidad) y los normal maps hechos de un bump.
- **Importación al abrir el proyecto**: en segundo plano, el editor comprime lo que no esté ya hecho y lo guarda en `Library/Cache/Textures` (un `.dds` por textura). La clave es la ruta, el tamaño y la fecha del archivo, así que mirar la caché no lee la imagen, y si cambias una imagen se vuelve a comprimir sola. Al abrir una escena ya solo se leen los `.dds`: cargar es más rápido que decodificar los PNG.
- La misma textura pedida por dos modelos a la vez se comprime una sola vez.
- La compresión anota si la textura tiene recortes por alfa (los materiales opacos no pasan a «recortados»).
- En las GPU sin BC (casi todos los móviles) las texturas siguen como antes.
- Compresor: bc7enc (MIT), en `CramionFX/vendor/bc7enc`.

### Escenas grandes sin congelarse
- **Variantes de material en hilos y sin copias**: un objeto con materiales propios hacía en el hilo principal una copia del modelo y leía, decodificaba y guardaba **todas** sus texturas, en el mismo frame. Una casa con 94 de esos objetos y 240 texturas de 4K dejaba el editor **67 segundos congelado**, llegaba a **21 GB de RAM** y se cerraba por falta de memoria de vídeo. Ahora la variante solo apunta las rutas de sus texturas (las texturas juntadas, una receta); se leen y decodifican al subirlas a la GPU, en su hilo y una vez por textura. Se hacen unos milisegundos por frame y la pantalla de carga espera a que estén todas. La misma casa: el peor frame pasa de 67,8 s a menos de 1 s y el editor pasa de 21 GB de RAM a unos 0,8 GB durante la carga.
- **Subida de modelos en hilos**: los modelos y texturas nuevos se crean en hilos aparte y el hilo principal solo los pone en su sitio, en orden, sin esperar nunca a la GPU. La cola de Vulkan se comparte con un cerrojo (render, ImGui, OpenXR y las subidas).
- Con el **streaming de texturas** activo, los modelos nuevos entran con un cuarto de lado y el streaming sube el detalle de lo que se ve grande mientras quede VRAM.
- **Cuenta de la memoria de vídeo** en el informe del streaming: cuánto ocupan texturas, destinos de render, mallas y buffers visibles por la CPU.
- Más marcas del perfilador dentro de la sincronización de actores (modelos nuevos, variantes, subidas, sockets), para que una captura de tirón diga qué tardó.

### Realidad virtual
- **Modelos de los mandos de Meta Quest 3** (Touch Plus) integrados, en la pose de agarre: hijos de un XR Controller coinciden con el mando de verdad, para ver dónde está y ajustar las manos a ojo.

### Materiales y rigging
- **Find And Build**: las texturas de un modelo importado (las que trae y las que encuentra en el proyecto por nombre: `piedra_albedo.png` → `piedra_normal.png`, `Piedra-Rough.png`, `PiedraAO.png`...) en un `.crmat` por hueco, puestos en el objeto y en los demás seleccionados. Entiende los empaquetados de Unity (Metallic-Smoothness, Mask Map de HDRP) y ORM.
- **Huesos como objetos**: el esqueleto de un modelo como jerarquía de objetos (cada hueso colgando de su padre) que siguen la animación.

### Scripting
- **Lua retirado del motor**: los scripts de juego son de C++ (o Visual Scripts). La API del motor es nativa de C++ y los scripts la usan con sus espacios de nombres (`Physics::`, `Audio::`...) o por nombre con `Api::call`, `Api::get` y `Api::set`. Se quitan sol2, el intérprete de Lua, el alias `Lua::` y el componente *Script* de Lua: las escenas antiguas que lo tengan se abren sin él (con un aviso en la consola).
- **Editor sin Lua**: el autocompletado y la ayuda de la API, la consola y los textos del editor hablan en C++ (*Desde un script: `Physics::raycast`*). Las plantillas de proyecto y la demo de minigolf traen sus scripts en C++.
- **Scripts de C++ en el servidor dedicado**: `cramion_server` carga `scripts/game_scripts.dll` y ejecuta los scripts como el player.
- **Scripts de C++ en Android**: al exportar, los scripts se compilan con el `clang++` del NDK (`ANDROID_NDK_HOME`, `ANDROID_NDK_ROOT` o el NDK del SDK de Android) en un `lib/<abi>/libgame_scripts.so` por arquitectura, y el APK lleva el proceso que los ejecuta. Sin NDK, un proyecto con scripts de C++ no se exporta y lo dice. Arreglado de paso lo que no compilaba para Android con API 26 (`memfd_create`, `posix_spawn`, `backtrace` y `from_chars` de decimales).
- **Manual reescrito en C++**: las páginas de la API de Lua dan paso a la referencia de C++ generada del SDK, y todos los ejemplos del manual son scripts de C++.
- **Visual Scripts sin Lua**: un intérprete en C++ ejecuta los `.crgraph` directamente (cadenas de ejecución, nodos puros, variables por objeto, Delay que sigue donde iba, temporizadores, Custom Event y Send Event, choques, acciones de entrada, depuración con puntos de parada y recarga en caliente).
- **Máquinas de estados sin Lua**: las condiciones son expresiones (`vida < 50 and not alerta`) y los estados mandan `OnStateEnter`, `OnStateUpdate` y `OnStateExit` a los scripts de C++ del objeto. En el editor, la casilla *Enviar OnStateUpdate* sustituye al código de cada estado; el código Lua de los proyectos antiguos se ve (solo lectura) y se puede borrar.
- **Scripts de C++ en Linux**: se compilan con clang++ o g++ a `.so` y corren aislados en `CramionScriptHost` (memoria compartida y un socket), con el mismo trato de fallos que en Windows (puntero nulo, excepción, bucle infinito, pila llena, memoria agotada, `abort()`). `clang-format` y `clangd` también se buscan en Linux. El servidor dedicado de Linux vuelve a tener scripts.

### Licencia
- **Licencia del Motor Cramion 1.2**: el **código fuente** se puede descargar, compilar, modificar y compartir gratis, manteniendo el copyright y la licencia y diciendo que es una versión modificada. Sigue sin poderse vender, revender ni resubir el motor, y los juegos siguen siendo tuyos, sin regalías.

### Splines
- **Spline** (curva Catmull-Rom, Bezier o lineal, abierta o cerrada, ancho y peralte por punto), **Extrusión por spline** (carretera con líneas, camino, río que mueve su `WaterBody`, muro, valla con postes, tubería, raíles con traviesas, cinta) pegada al terreno, y **Seguir spline** (bucle, ida y vuelta, una vez). *GameObject > Spline*; puntos arrastrables en la Escena; *Aplicar al terreno* allana y pinta debajo (el río excava su cauce). C++: `Spline::create`, `entity().splinePoint`, `closestSplineDistance`, `playSplineFollower`...

### Interfaz
- **Scroll View** (rueda, arrastre con inercia, barra, recorte), **Desplegable**, **Layout Group** (columna, fila, rejilla, ajustar al contenido) y **Máscara**. Nuevos en *GameObject > UI*.
- **Texto enriquecido** (`<b> <i> <u> <s> <color> <size> <br>`), **fuentes propias** (.ttf/.otf de Assets), contorno, negrita, cursiva e interlineado.

### Mundos grandes
- **World Partition** (`WorldPartition`, `StreamingSource`, `AlwaysLoaded`): en Play y en el juego solo están cargadas las celdas cercanas; lo lejano sale del mundo y vuelve poco a poco (por frame). Rejilla en la Escena.
- **HLOD**: *Construir HLOD* junta y simplifica (meshoptimizer) las mallas de cada celda con su color medio; se ven de lejos con la celda descargada.
- **Streaming de texturas por mips**: cada modelo sube sus texturas al detalle que pide su tamaño en pantalla (`render.streaming.TextureMips`, `TextureBias`).
- **Job system** (`jobs::schedule`, `jobs::parallelFor`, CVar `jobs.Threads`): el relieve y la pintura del terreno y los lightmaps ya lo usan.
- **World Partition más rápido**: cada repaso solo mira las raíces nuevas, borradas o que cambiaron de celda (antes recorría el mundo entero, cada hijo y cada frame) y descarga unas pocas celdas por frame.

### Multijugador
- **Netcode**: interpolación con búfer por la hora del dueño, extrapolación, giro comprimido (smallest three), relevancia por distancia, velocidad máxima con corrección del dueño (anti-trampas), historia para la compensación de lag (`Network::lagCompensatedRaycast`, `Network::positionAt`), `Network::stats()` y simulador de latencia y pérdidas (`Network::simulate`).
- **Servidor dedicado** `CramionServer` / `<Juego>Server.exe` (sin ventana ni GPU, ritmo fijo, `--port --max-players --tick`), opción en *Configuraciones de compilación*; `Network::isDedicated()`.
- **Chat de voz** (micrófono a 16 kHz, mu-law, búfer anti-saltos, pulsar para hablar o por voz, volumen por distancia): `Voice::` en C++.

### IA
- **Multitudes** (`CrowdSpawner`): cientos de agentes con navmesh que deambulan, recorren puntos, siguen u huyen, con decisiones repartidas entre frames y culling por distancia.

### Render
- **Volumen de niebla** (`FogVolume`, caja o esfera, dentro de la luz volumétrica con sombras).
- **Pelo**: modelo de material *Pelo (hair cards)* (Kajiya-Kay con dos brillos desplazados).
- **Sondas dinámicas (DDGI)**: con iluminación horneada y trazado de rayos las sondas se rehacen solas (`rt_probes.comp`).
- **Lightmap de superficie**: texeles de luz rebotada en el mundo pegados a la geometría (tabla hash dispersa), con el detalle de un lightmap y sin UV2.
- **Filtro de daltonismo** en la composición (Machado 2009: corregir o simular).

### Gráficos: 40 errores de los shaders corregidos
Auditoría de todos los shaders (con las capas de validación de Vulkan en nueve configuraciones del banco de render: sin errores):
- **Normales y escalas**: objetos con escala no uniforme o negativa (espejo) se iluminaban mal en mallas animadas, superficies y meshlets (matriz de cofactores y signo del determinante). La esfera de culling de los meshlets usa la mayor escala y el cono solo con escala uniforme. Teselado y fluidos con la proyección invertida (`abs`).
- **Iluminación**: pelo iluminado por el sol con su sombra, niebla sin el `/π` que la oscurecía, la LUT del cielo sin costura, `linearDepth` correcto en cámaras ortográficas (también en SSR, volumétrica y fuego), GI horneada con `texelFetch` exacto, brillo de terciopelo (sheen) ×π, pesos del terreno solo de las capas que existen y sin normales NaN.
- **Trazado de rayos**: cara delantera/trasera en los impactos (las sondas ya no ven el interior de las paredes), caché de radiancia sin carreras al añadir, semilla aleatoria con hash (sin patrones), superficies con la normal geométrica, reflejos con el LOD de textura correcto y OMM con márgenes seguros.
- **Posproceso**: motion blur con la reproyección de TAA, DOF con el radio correcto, foco con 2 Vec4, RCAS limitado, historial de SSR premultiplicado, SSGI sin valores infinitos y swapchain en formato UNORM (antes, sRGB doble en algunas GPU).
- **Agua y efectos**: olas del océano con el «chop» hacia el lado correcto (crestas afiladas, valles anchos: prueba nueva), lagos girados que flotan bien, cáusticas del río sin saltos, vorticidad de los fluidos, partículas VFX en espacio lineal y premultiplicadas, flipbooks por fotogramas enteros, zonas de fuego ordenadas por profundidad y vóxeles con el tiempo del frame anterior.

### Accesibilidad
- *Ventana > Accesibilidad* y `Accessibility::` en C++: daltonismo, tamaño del texto y de los subtítulos, fondo de subtítulos, alto contraste, reducir movimiento y temblor de cámara (`Camera::shake`, nuevo).

### Mods
- *Permitir mods*: carpetas con `mod.json`, `Assets/` y un `main.crgraph` (Visual Script) o `main.crprefab`, o `.datapack`, en `<juego>/Mods` y en los datos del jugador; `Mods::` en C++. Un mod con `main.lua` se monta pero avisa de que su código ya no se ejecuta.

### Herramientas
- **Informe de cierres**: pila con funciones y líneas, contexto (versión, GPU, escena, memoria), últimas líneas del registro, `abort`/`terminate`/virtuales puras, y el aviso con el informe al volver a abrir el editor.
- **Linux**: capa de plataforma (ventana X11, teclado con XIM, ratón con captura, superficie Vulkan Xlib), preset `linux-release` y servidor dedicado nativo. El reproductor con ventana sigue siendo de Windows.

### Pueblos y ciudades medievales
- **Generador de pueblos** (*Ventana > Generador de casas y pueblos*, pestaña *Pueblo*; también en el generador de terreno y por MCP con `generate_settlement`): **aldea**, **pueblo** o **ciudad amurallada** sobre el terreno, en el sitio más llano y seco o delante de la cámara. Calles principales que salen de la plaza buscando lo llano y siguen como caminos, callejas, calle de ronda; plaza con **pozo** y **mercado**; **iglesia** con campanario, interior con bancos y altar; **taberna** con barra, barriles y cuartos; **herrerías** con fragua, yunque y cobertizo; tiendas; **graneros** con pajar y cuadras; **campos** con hierba seca, surcos y vallas; **molino** con aspas que giran en Play; y en las ciudades **murallas** con adarve, almenas y torres que siguen el terreno, una **puerta** con torreones y rastrillo en cada camino que entra y la **torre del homenaje** en lo más alto. Las casas se ponen con la puerta a la calle sin pisarse entre sí ni pisar calles, plaza, agua o murallas (con la caja real de cada modelo). Plaza, calles y el pie de la muralla se allanan y se pintan; la vegetación se aparta. Objetos sueltos: barriles, cajas, carros, pacas, leña, bancos. Misma semilla, mismo pueblo; Ctrl+Z lo deshace con su terreno.
- **Casas con interior**: hogar con fuego y luz, mesa y bancos, camas, arcones, alacenas y estanterías con tarros, barriles, alfombras, vigas y, en las de varias plantas, forjados con hueco de escalera, escalera y barandilla (todo con colisión). Usos: **vivienda, taberna, herrería y tienda**. Las ventanas ahora son de vidrio transparente (el `Vidrio.crmat` sin tocar se actualiza solo).
- Estilos nuevos: **casa de entramado** (planta baja de piedra, dos o tres plantas de vigas y enlucido que vuelan sobre la calle, tejado de teja) y **cabaña de paja**. Cinco materiales nuevos compartidos: enlucido, paja, teja, tela y vigas.
- Edificios sueltos (pestaña *Edificio*, MCP `generate_building`): iglesia, granero, pozo, puesto, torre del homenaje, puerta de muralla, molino y objetos.

### Terreno
- **Aplanar terreno** (`TerrainFlatten`): deja plano el terreno bajo el **AABB** de las mallas del objeto (girado con él), a la altura de su origen o de la base de la malla, con talud suave y tierra pintada debajo, para que el terreno no tape las casas. Lo llevan todas las casas y edificios generados. En el editor se rehace al soltar el objeto tras moverlo y el sitio de antes vuelve a como estaba (también al borrarlo o deshacer). MCP `flatten_terrain`.
- Nuevas herramientas de terreno en `TerrainTools`: `flattenFootprint`, `footprintHeight`, `paintFootprint`, `flattenPath`, `paintPath` y parches para restaurar.

### Rendimiento
- **Texturas compartidas entre modelos**: la misma imagen en varios modelos (materiales `.crmat` comunes) se sube **una sola vez** a la GPU (caché por contenido). Antes cada modelo llevaba su copia de todas las texturas: un pueblo con unas decenas de edificios distintos (14 materiales con texturas) pasaba de los 6 GB de VRAM y el PC se trababa.
- Las piezas de un modelo ya no cargan las texturas de los huecos de material que no usan (la puerta de una casa leía, decodificaba y subía las de los 14 materiales). Menos RAM y crear pueblos tarda menos.
- **GPU: no se calcula lo que no se ve**. Con el trazado de rutas activo, la GI, los reflejos, las sombras RT y el SSAO (que el trazado sustituye) ya no se calculan. Con la GI apagada y RT encendido, no corre su filtro (SVGF). La luz volumétrica sin densidad ni volúmenes de niebla no se dibuja.
- **Shader de iluminación más barato**: primero el término de sombra RT y, si el píxel ya está en sombra, sin mapa de sombras, sombra de contacto ni BRDF; lectura del G-buffer con `texelFetch`; colores de las luces ya en lineal desde la CPU (antes, `pow` por luz y píxel en diez shaders); el reflejo de reserva solo donde falta SSR. Menos pasos en los filtros à-trous (potencias con multiplicaciones) y en la volumétrica (transformación de cascada precalculada).
- **Sombras en cascada**: menos cambios de pipeline, descriptores y buffers (antes por cada objeto), una caja por actor para descartar antes y la matriz luz×objeto una sola vez.
- **CPU del render**: clave binaria para las variantes de material (antes, texto con el UUID por objeto y frame), rig solo en las mallas con esqueleto, los huesos se intercambian en vez de copiar el Animator entero y la lista de cristales se guarda por modelo.
- **Sistemas del juego**: océano con tabla de giros en la FFT (de 2,4 a 0,6 ms por frame), la línea del río una vez por paso de física (no por cuerpo), sprites 2D con su textura por ruta (de 3,6 a 0,13 ms con 5000), navegación, física 2D y Character Controllers que no reescriben lo que no cambió, IK que recalcula solo los huesos afectados y el audio sin rayos de oclusión para los sonidos parados.
- El perfilador de GPU da también los tiempos crudos del último frame (`lastTimings`), para medir sin el suavizado.

### Física
- **BoxCollider como en Unity**: al añadirlo (Inspector, `entity().addComponent`, MCP `set_component`) toma el **AABB de la malla** del objeto (o de las de sus hijos, con su giro y escala) y la escala del Transform lo multiplica igual que a la malla. También la esfera (mayor media medida) y la cápsula (a lo largo del eje más largo). Botón *Ajustar a la malla* y *Restablecer valores* lo recalculan; `entity().fitColliderToMesh()`, MCP `fit_collider`, C++ `PhysicsSystem::fitColliderToMesh` / `localMeshBounds`.

## 2.3.0

**Android en casi todos los móviles, PC de gama baja mucho más rápidos y trazado de rayos sin hormigueo.** El juego exportado a Android ya arranca en móviles con Vulkan 1.0 y 1.1 y en los de 32 bits, se dibuja a la resolución que el móvil puede mover y lee las texturas DDS en cualquier GPU. En un PC de gama baja las sombras del sol y los efectos apagados dejan de costar. Las sombras y los reflejos por rayos ya no hierven sobre los objetos. Y la realidad virtual como en Unity: coger y lanzar con las manos, UI en el mundo y Play on VR.

### Android
- **Modo compatible del render** (Vulkan 1.0 en adelante): en Android el renderizador usa siempre un camino que funciona con la GPU de cualquier móvil con Vulkan (Adreno, Mali, PowerVR, Xclipse); en PC, con GPU antiguas. El *dynamic rendering* y *synchronization2* se emulan con render passes y barreras clásicas, los shaders van en SPIR-V 1.0 y todo cabe en los límites que garantiza el perfil Android de Vulkan (16 texturas por shader, 4 storage buffers, 4 destinos de color, grupos de 128 hilos). Lo que no cabe (luz volumétrica, sondas de reflexión, la oclusión del cielo desde arriba; líquidos y VFX Graph en las GPU más limitadas) no se dibuja. Antes el juego pedía Vulkan 1.3 y en muchos móviles no arrancaba. Probado emulando los perfiles Android de Vulkan 2021 (Vulkan 1.0) y 2022 (1.1) con las capas de validación: sin errores.
- **Móviles de 32 bits** (`armeabi-v7a`: Android Go y mucha gama baja): el APK lleva también la librería de 32 bits (*Incluir armeabi-v7a*, activado por defecto). Si falta junto al editor, la exportación lo avisa.
- **Android 8.0 o superior** (API 26; antes Android 10).
- **Texturas DDS en todas las GPU**: las comprimidas (BC1-BC5 y BC7) se descomprimen al cargarlas si la GPU no las lee (casi todas las de móvil: Mali, PowerVR). Antes el modelo no se podía crear y el juego no arrancaba en esos móviles. Comprobado contra la GPU: BC7 sale idéntico; en BC1-BC5 se sigue la especificación (cada GPU redondea un poco a su manera).
- **Resolución de la imagen** (*Perfil móvil > Resolución*): el lado corto como mucho 720p en calidad Baja, 900p en Media y 1080p en Alta (la nativa en Ultra), o uno fijo. La pantalla la escala sin coste: un móvil de 2400x1080 tiene 2,25 veces los píxeles de 720p y dibujarlos todos era lo que más FPS quitaba. Los toques y la interfaz se ajustan solos.
- **Perfil móvil más ligero**: sombras de 1024 en Baja y Media (1536 en Alta), texturas de 1024 como mucho en Baja y Media (sin BC van sin comprimir y la memoria es la del teléfono) y la resolución interna ya no empieza recortada otra vez por el presupuesto (se quedaba en un tercio, borrosa).
- **El presupuesto adaptativo funciona en las GPU sin timestamps** (algunas Mali y PowerVR): usa el tiempo del frame. Antes veía 0 ms, creía que sobraba tiempo y subía la calidad al máximo.
- El APK lleva solo los shaders del modo compatible (la mitad de tamaño).
- Al exportar avisa si el proyecto tiene scripts de C++: todavía solo se ejecutan en Windows (Lua y los scripts visuales sí funcionan en Android).

### Rendimiento en PC de gama baja
- **Sombras del sol**: con la cámara, el sol y la escena quietos ya no se redibujan (antes la cascada cercana se redibujaba y se copiaba cada frame). Sin personajes animados, lo estático se dibuja directo al mapa, sin la copia de la caché (64 MB por cascada de 4096). Con las sombras del sol apagadas, el mapa se limpia una sola vez. Bistro con el preset Bajo: de 5,24 a 1,66 ms de GPU con la cámara quieta (RTX 4060 Ti, 1080p).
- **Cascadas intercaladas en gama baja**: la cercana se redibuja cada 2 frames y las demás en los frames de en medio (una cascada por frame en vez de dos): con la cámara girando, las sombras pasan de 2,25 a 0,63 ms. Si una cascada dibujada unos frames antes no llega a un punto (la cámara giró), se usa la siguiente en vez de dejarlo sin sombra.
- **Lo apagado ya no cuesta**: la GI de pantalla (0,7 ms), el dibujo del SSAO, los reflejos de pantalla con su historia y los rayos de luz (también de noche o con el sol fuera de la vista) ya no se calculan si están apagados.
- **El cielo y el IBL** solo se rehacen si cambia algo (sol, luna, entorno, suelo mojado): en una GPU integrada eran milisegundos cada frame para obtener lo mismo.
- **Iluminación ligera**: nueva palanca del presupuesto adaptativo, sin las sombras suaves de contacto del sol (PCSS) ni la oclusión del cielo desde arriba.
- **Perfil de gama baja** (GPU integrada o con menos de 3 GB de VRAM): arranca ya ligero (sombras de 1536 intercaladas, sin sombras de contacto, iluminación ligera y 67 % de resolución; lo que sobre lo devuelve) y, si va muy por encima del presupuesto, mide y baja más deprisa. `CRAMION_HARDWARE_TIER=low|medium|high|ultra` fuerza el perfil.
- Con calidad completa y trazado de rayos, Bistro pasa de 9,46 a 7,16 ms de GPU con la cámara quieta.

### Trazado de rayos
- **Sin hormigueo sobre los objetos**: las sombras por rayos (luces locales y sol) se acumulan en el tiempo por luz, con recorte por los vecinos para que no dejen estela al moverse; los reflejos por rayos tienen su propio filtro temporal y espacial según la rugosidad; sus rayos siguen las normales visibles (GGX) y todos salen de la normal geométrica, sin acné en el borde entre luz y sombra. Con la imagen quieta, los píxeles que cambian de un frame a otro pasan del 0,61 % al 0,03 %.

### Realidad virtual
- Botón **Play on VR** al lado de Play: conecta el casco, juega en él y **Stop VR** lo suelta (SteamVR o Meta vuelven a su casa). Ya no hace falta reabrir el editor; el Play normal nunca toca el casco.
- **Runtime de OpenXR** (*Editar > Runtime de OpenXR (VR)*, `vr_runtime=` en `game.ini`): en *Automático* se usa SteamVR si está abierto, luego el runtime activo de Windows y luego Meta, el primero que vea un casco. Un **Quest por Steam Link o Virtual Desktop** no se encontraba si el runtime activo de Windows era el de Meta (los juegos de OpenVR, como VRChat, sí iban). Si no hay casco, se explica qué pasó con cada runtime.
- **SteamVR se quedaba trabado**: el editor abría la sesión de VR pero no le daba frames fuera del Play. Al soltar el casco ahora se cierra la sesión de forma ordenada.
- **Una cámara por ojo, como Unreal**: los dos ojos son vistas principales del render, con lo mismo que se ve en el motor (TAA, trazado de rayos, SSR, GI, post-proceso) y **a la resolución del casco** (antes, la de la ventana estirada: borroso). Cada ojo lleva **su propia historia temporal** (TAA, reflejos y luz rebotada, su vista-proyección anterior y los mismos huesos previos), así que los ojos ya no se mezclan entre sí. Las sombras (con una cámara que cubre los dos ojos), el cielo, las simulaciones y la exposición se hacen una vez por frame. Con FSR 3 o DLSS, en VR se escala con el TAA del motor (sus SDK no llevan historia por ojo). Una sola imagen para los dos ojos sigue como opción (*Editar > VR: una cámara por ojo*, `vr_mono=1` en `game.ini`), pero sin profundidad todo parecía **gigante y las manos lejísimos**.
- **La luz y las sombras se ennegrecían al mover la cabeza**: la iluminación, el SSAO, la GI de pantalla, los reflejos, la luz volumétrica y el fuego reconstruían la posición desde la profundidad suponiendo una proyección centrada; la de cada ojo de un casco es asimétrica, así que en VR todo se calculaba en sitios desplazados. Ahora usan la proyección completa (en PC quita además el pequeño error del jitter del TAA).
- **De pie sin suelo**: si el runtime no da el suelo de la habitación (STAGE), los ojos quedaban a ras del suelo del XR Origin y todo se veía gigante. Ahora la cabeza va a la *Altura de la cabeza* del XR Origin; el registro dice qué suelo se usa.
- Los LODs en VR salen de la cabeza (la misma para los dos ojos), no de la cámara del editor.
- **Coger y lanzar con las manos** (como el XR Interaction Toolkit de Unity): **XR Interactor** en cada mano (agarre para coger lo que toca la mano o lo que apunta el rayo, láser visible, vibración) y **XR Grabbable** en los objetos con Rigidbody: mientras se sostienen siguen a la mano **con física** (chocan con mesas y paredes) o pegados a ella, se pueden coger por un punto de agarre (herramientas) y al soltarlos salen con la velocidad de la mano.
- **UI en el mundo**: el Canvas tiene *Modo: Mundo (VR)* (como World Space en Unity): un panel en la escena que se ve en el casco y en todas las vistas y se usa con el rayo y el gatillo (botones, casillas y sliders, con sus eventos a los scripts de Lua y de C++). Cada panel se pinta en su textura con las mismas letras e imágenes que la UI de la pantalla y se dibuja tras el tono, con la profundidad de la escena.
- **Lo que se coge ya no choca con el jugador**: los XR Grabbable atravesaban mal la cápsula del Jugador VR (al acercarlos al cuerpo te empujaban y al andar los arrastrabas). Ahora la cápsula del XR Player los ignora, con casco o sin él (*Chocar con lo que se coge* en el XR Player para volver a chocar). Nuevo `PhysicsSystem::ignoreCollision(a, b)` / `Physics.ignoreCollision(a, b)` en Lua y C++ (como `Physics.IgnoreCollision` de Unity): parejas que no chocan, también con la cápsula de un Character Controller; lo que ya se tocaba se suelta al momento.
- **Plantilla Realidad virtual (VR)** (como la de Unity): Jugador VR con física, mesa con objetos que se cogen y se lanzan, linterna con punto de agarre, muro de cajas y un panel de UI en el mundo con su script de **C++** (`MenuVR.h` + `MenuVR.cpp`).
- Herramienta `cramion_stereo_check`: el render en estéreo sin casco (como `-emulatestereo` de Unreal) en una ventana invisible con las capas de validación; guarda el ojo derecho y la misma cámara en PC para compararlos. `VulkanRenderer::readSceneImage` copia la última imagen a la CPU.
- **El render temblaba al mover la cabeza**: el juego iba a ~30 FPS en el casco porque la ventana volvía a dibujar toda la escena (lo mismo que costaba el casco), y el runtime repetía frames. Ahora el espejo de la ventana es la imagen del casco (no se dibuja otra vez), la segunda vista del editor no se dibuja en VR y la **resolución adaptativa va siempre a los Hz del casco** (72/90/120). En VR se quitan el motion blur, la profundidad de campo, la distorsión de lente, la aberración cromática y el grano.
- **Jugador VR en primera persona con física** (*GameObject > Realidad virtual > Jugador VR*, componente **XR Player**): XR Origin + Character Controller. Stick izquierdo para andar (hacia la cabeza o la mano), stick derecho para girar (por pasos o suave), A para saltar, pulsar el stick para correr. **De pie**: andar por la habitación mueve la cápsula chocando con las paredes y agacharse de verdad agacha la cápsula. **Sentado**: la altura de la cabeza del XR Origin; agacharse con el stick derecho abajo.
- `CharacterController` `move()` llamado cada frame ya no quita la interpolación (el personaje no da tirones).

### Arreglos
- **Una línea de rayas oscuras en el borde de abajo de la imagen**: la normal que se reconstruye de la profundidad salía con ruido en la primera y la última fila (y columna) y dejaba píxeles sueltos en sombra.
- El desenfoque del SSAO repetía vecinos en los bordes de la imagen.
- **El editor se cerraba al listar las plantillas** (*Nuevo proyecto*) si en Descargas había un archivo con un emoji en el nombre.
- Los líquidos daban un error de validación en el modo compatible.

### Herramientas
- `cramion_render_bench` (desarrollo del motor): banco del render sin ventana con el tiempo de GPU de cada pasada y el ruido temporal (el hormigueo), los escenarios de demostración, cámara en órbita, un personaje animado, perfil de hardware forzado, presupuesto congelado, emulación de Android y la comparación de la descompresión BC con la GPU. `CRAMION_SHADOW_MARKS=1` mide cada cascada por separado en el perfilador.

## 2.2.0

Rendimiento con **Insights** (perfilador de CPU con capturas para Perfetto) y presupuestos para animación, partículas y audio; **pies en el suelo rehechos** para humanos y animales (sin pies flotando, escaleras sin tirones, rodillas que siempre se doblan bien) y el audio que **se para de verdad** al dar Stop.

### Rendimiento
- **Insights** (*Ventana > Insights*): perfilador de CPU con árbol de zonas (media, propio, p95, máximo, llamadas), resumen del frame (p50/p95/p99, tirones), contadores y capturas **`.crtrace`** que se abren en Perfetto o `chrome://tracing`. Los **tirones se capturan solos** (`prof.HitchMs`) y la consola dice qué zona se comió el frame, también en el juego exportado. API: `CR_PROFILE_SCOPE`, Lua `Profiler.*`, herramienta MCP `profiler`.
- **LOD de animación**: los personajes lejanos o detrás de la cámara se animan menos veces por segundo (`anim.lod.*`).
- **Presupuesto de partículas** (`fx.particles.Budget`): los emisores frenan al acercarse al límite y nunca se pasa; los lejanos no emiten ni chocan.
- **Voces de audio virtuales** (`audio.MaxVoices`): solo se mezclan las que más se oyen; las demás siguen el tiempo y vuelven donde tocaría.
- **Lua profiler**: cada script es una zona y avisa si pasa de `lua.BudgetMs`.
- Los clips `.cranim` se leen más rápido (sin copiar los arrays de claves).

### Animación e IK
- **Pies en el suelo, rehechos** (humanos y patas de animales, un mismo solver `anim/FootPlacement`):
  - Los pies **ya no flotan** al andar ni de pie: el IK blando encogía la pierna casi recta aunque el objetivo fuera su propio pie (2-4 cm en el aire, más con *Bloquear pies*).
  - **Escaleras y obstáculos**: cada pie mira el suelo bajo el tobillo y bajo la punta (la punta no se mete en el escalón) y el pie que va por el aire sube antes de llegar a la tabica. El suelo de cada pie se guarda en el mundo: cuando el Character Controller sube o baja un escalón de golpe, el pie apoyado se queda y la cadera ya no pega un salto.
  - Solo los pies que la animación apoya bajan a buscar el suelo y sujetan la cadera; el que va por el aire sigue a la cadera.
  - **En el aire** (saltar, caer) el IK se aparta solo: el Character Controller dice si pisa suelo; sin él, por cómo sube o cae. Al despegar ya no hunde la cadera ni estira las piernas hacia el suelo.
  - **Rodillas**: con la pierna recta en la animación se doblaban hacia cualquier lado (hacia dentro, contra la otra pierna, o hacia atrás al subir un escalón); ahora siempre hacia delante. Los codos, hacia atrás. Las patas de animal se doblan como en su pose de reposo y ninguna articulación queda al revés (FABRIK con la pata recta no sabía hacia dónde doblarla).
  - El rayo de los pies ya no cuenta lo que empieza **dentro de una pared** o de un escalón alto (el pie saltaba hacia arriba y se giraba de lado), ni paredes o techos, ni colliders del **propio personaje** que cuelgan de su Rigidbody o Character Controller en otra rama.
  - **Bloquear pies** se suelta al girar, si la pierna ya no llega (antes despegaba el pie del suelo) o si el pie clavado quedaría al otro lado del cuerpo (las piernas se cruzaban).
- **Patas procedurales**: el pie ya no se sube a cajas o mesas que tiene al lado (el rayo salía ~0.75 m por encima del cuerpo) y el cuerpo se inclina como mucho 35°.
- **IK blando**: brazos y piernas ya no se bloquean rectos de golpe al llegar a su largo, y un objetivo fuera de alcance deja de tirar del miembro (antes cualquier cosa cercana lo estiraba).
- **Pies en el suelo** ya no pisan a otros personajes, ragdolls ni objetos dinámicos.
- **`crossFade(estado, segundos)`** (como `Animator.CrossFade`): saltar a un estado del Animator desde Lua o C++; espera a que su clip esté leído (nunca pose T). `animatorState()` y `animatorStateTime()`.
- **Retargeting** de esqueletos cuyo reposo no pisa el suelo (BVH, Motifect): ya no flotan. Se reconocen esqueletos que llaman `Leg` al muslo y `Shin` a la espinilla.
- **FBX solo de animación** (sin malla): se importan y sus clips se extraen; herramienta MCP `extract_clips`.

### Física
- El **ragdoll** de un personaje no choca con su propia cápsula y los personajes no se suben encima de un cuerpo caído.

### Arreglos
- **Audio al parar el Play**: la lluvia, el viento y los truenos del ambiente y la cola de la reverberación seguían sonando en el editor (fuera del Play nadie bajaba sus niveles). Ahora al parar se calla todo, cada sonido se libera y el volumen y el paso bajo del oyente vuelven a lo normal. **Pausar el Play** también pausa el audio (fuentes, sonidos sueltos, ambiente y ecos) y sigue donde iba.
- Cerrar el editor con scripts de C++ cargados podía colgarse o fallar al salir.
- El juego exportado siempre se cierra (si algo se atasca al salir, se termina a los 8 s) y deja en el log lo que tardó cada paso del cierre (`CRAMION_TRACE_SHUTDOWN=1`).
- Lluvia y viento sintetizados más bajos (la lluvia fina sonaba como un aguacero).
- MCP `list_assets` sin carpeta no devolvía ningún asset.

## 2.1.0

Incluye también todo lo de la 2.0.0 (más abajo), que no se publicó por separado.

### Grafos de nodos
- **Shader Graph** (`.crshadergraph`): materiales con nodos como el Shader Graph de Unity o el editor de materiales de Unreal. Entradas (UV, tiempo, posición, normal, vista, color de vértice...), propiedades que salen en el Inspector del material, texturas (también triplanar), matemáticas, ruido (valor, Perlin, Voronoi), Fresnel, panner, mezcla de normales y una salida con color, alfa, metal, rugosidad, oclusión, emisión, normal y desplazamiento de vértices. Genera un `.crshader` normal (recompila al momento, funciona en Android) con **vista previa** en una esfera, el **código generado** y los errores de compilación marcados en su nodo.
- **VFX Graph** (`.crvfx`): partículas simuladas **enteras en la GPU** (de cientos a cientos de miles) con contextos Spawn / Initialize / Update / Output: caudal, ráfagas, por distancia y por evento; formas (esfera, caja, cono, círculo, línea, superficie de un modelo); gravedad, viento, rozamiento, turbulencia (curl noise), atractores, vórtices, **colisión con la escena** por el buffer de profundidad, con planos y esferas; color y tamaño en la vida, color por velocidad, partículas suaves, flipbook, estiradas por la velocidad e iluminadas. **Parámetros expuestos** que cambian el Inspector y los scripts (`setEffectFloat`, `sendEffectEvent`...). 10 plantillas (fuego, humo, explosión, magia, nieve, lluvia...).
- **Visual Scripting** (`.crgraph`, como los Blueprints): eventos, flujo (Branch, Sequence, For, While, Delay, Do Once, Flip Flop, Gate), variables expuestas, matemáticas y **cualquier función de la API como nodo**. Corre en Play y en el juego; los nodos que se ejecutan **se iluminan**, los pines enseñan su último valor y hay **puntos de ruptura** (F9) que pausan el juego.
- **Behavior Trees** (`.crbt`) con pizarra, como los de Unreal: Selector, Sequence, Parallel, Random; tareas (Move To con NavMesh, Wait, animaciones, Run Script...), decoradores con **observer aborts**, servicios (vista con línea de visión, oído, el más cercano con un tag...). **Depuración en vivo**: la rama activa brilla, cada nodo enseña su último resultado y la pizarra se puede cambiar.
- **Diálogos** (`.crdialog`) con su editor de nodos: líneas, opciones con condición, condiciones, variables, eventos y saltos, una **caja de diálogo** de UI lista para usar y una prueba del diálogo sin dar Play.
- Un lienzo de nodos común para todos los editores: zoom, desplazar, selección por caja, copiar/pegar/duplicar, comentarios y un buscador de nodos (Espacio o clic derecho; soltar un enlace en el vacío crea un nodo conectado).

### Juego
- **Partidas guardadas**: `Save.save("slot1")` / `Save.load`, ranuras con fecha, escena y tiempo jugado, autoguardado, valores sueltos y el componente **Saveable** (transform, física, componentes elegidos y estado del script con `OnSave`/`OnLoad`). Se escriben en segundo plano. Ventana *Partidas guardadas*.
- **Localización**: tabla de textos por idioma (ventana *Localización*), CSV para traductores, argumentos `{0}` / `{nombre}`, **plurales** por idioma y una *Clave de localización* en los textos de la UI que cambian solos con el idioma (`Text.setLanguage`).
- **Repeticiones**: graba y reproduce el juego (objetos, animaciones y sonidos) con línea de tiempo, cámara lenta, cámara libre, marcadores y archivos `.crreplay`; con *Últimos N segundos* sirve para killcams. API `Replay.*`.
- **Motion Matching** (`.crmmdb`): animación por búsqueda en una base de fotogramas, como el Pose Search de Unreal: trayectoria predicha con muelles, pies y cadera, etiquetas e inercialización. Editor de la base y trayectorias de depuración en la Escena.
- **Destrucción**: *Ventana > Fracturar* parte una malla en trozos de Voronoi (con varios niveles y trozos pequeños alrededor de un punto) y el componente **Destructible** la rompe con golpes fuertes o con `entity:fracture(punto, fuerza)`; escombros que encogen y desaparecen y un máximo de trozos en la escena.
- **Vehículos completos**: curva de par, caja de cambios automática o manual, diferenciales (4×4 con reparto), barras estabilizadoras, curvas de fricción de los neumáticos, Input Actions, sonido de motor que sigue a las rpm y derrape con humo. **Asistente de vehículo** que monta las ruedas solo buscando su nombre. `vehicleState()`, `setGear`.

### 2D
- **Sprites** con *Sprite Editor* (cortes por rejilla, filas/columnas o automáticos, pivote, píxeles por unidad, filtro Point), **Sprite Animator**, **Luces 2D**, capas de orden y modo mosaico.
- **Tilemaps** por capas con **Rule Tiles** (autotiling de bordes y esquinas), **paleta** para pintar en la Escena (pincel, rectángulo, relleno, borrar, gotero) y **Tilemap Collider 2D** sin costuras.
- **Física 2D** propia (Rigidbody 2D, colliders de caja, círculo, polígono, tilemap y composite, triggers, plataformas de un sentido), eventos `OnCollisionEnter2D`/`OnTriggerEnter2D` y `Physics2D.raycast/overlap*`.
- **Vista 2D** en el editor y cámaras **ortográficas** en el juego.
- Plantilla **Plataformas 2D**.

### Iluminación horneada
- *Ventana > Iluminación*: la luz rebotada se hornea una vez en la CPU (todos los núcleos, BVH, varios rebotes, luces puntuales y focos con sombra, superficies emisivas y cielo) en **volúmenes de sondas** (componente *Light Probe Volume*; si no hay, uno automático). En el juego sustituye al SSGI o a los rayos y casi no cuesta: luz rebotada en **Android** y en PCs sin trazado de rayos, para lo estático y lo que se mueve. Se guarda junto a la escena (`.crbake`) y va con el juego.

### Flujo de trabajo y plataforma
- **Control de versiones (Git)** en el editor: cambios, diferencias, preparar, commit, push/pull, ramas e historial; inicializa el repositorio con `.gitignore` y Git LFS para los binarios.
- **Pruebas automáticas**: `Test.case` y `Assert` en `*.test.lua`, pruebas de edición y de Play (esperan frames, segundos o a que se cumpla algo), ventana *Pruebas (Test Runner)* y `CramionEditor.exe --run-tests <proyecto> --junit resultados.xml` para integración continua.
- **Steam** (Steamworks, sin incluir el SDK): logros, estadísticas, marcadores, Rich Presence, overlay, Steam Cloud, Workshop y salas; se configura en *Configuraciones de compilación* y el juego funciona igual sin Steam.
- **Recarga en caliente de C++ con estado**: guardar un `.cpp` en Play recompila y cambia la DLL **sin parar el juego**, conservando las propiedades y lo que guarden `onBeforeReload`/`onAfterReload`; un aviso dice si se recargó o el primer error.
- Avisos flotantes en el editor y herramientas MCP nuevas: `run_tests`, `test_results`, `bake_lighting`, `lighting_state`, `create_vfx`, `vfx_control`, `create_visual_script`, `create_shader_graph`, `create_behavior_tree`.
- Plantilla **Coches**: un coche con motor, marchas y cámara de persecución en una pista con rampas.

### Notas
- Linux: la plataforma *Linux (x64)* ya se puede elegir y configurar en *Configuraciones de compilación*, pero el reproductor nativo de Linux aún no existe (los juegos de Windows funcionan con Proton).
- La iluminación horneada usa sondas (no lightmaps por texel); el generador de UV de lightmap ya existe en el motor y queda para una versión siguiente.

## 2.0.0 (publicada dentro de la 2.1)

### Streaming de modelos y animaciones
- **Carga en segundo plano**: los modelos se leen en hilos de fondo (el `.crdata`, sus texturas y sus LODs) y aparecen al terminar, sin congelar el frame al abrir una escena ni al **instanciar en el juego**. Si otro sistema (la física de un Mesh Collider) necesita el mismo modelo, espera a ese hilo en vez de leerlo dos veces.
- **Subidas a la GPU poco a poco**: lo nuevo se sube en orden, unos milisegundos por frame. Antes, cada modelo nuevo hacía subir la escena **entera** (todas las mallas y texturas, parando la GPU): instanciar algo daba un tirón tanto mayor cuanto más grande la escena.
- **Animaciones en segundo plano**: los clips sueltos (`.cranim`, p. ej. los de Mixamo de un Animator) se leen y convierten en otro hilo y se **precargan** todos los del controlador en cuanto aparece el personaje; antes, el primer uso de cada clip era un tirón. Mientras su clip llega, el personaje no se dibuja (nunca en pose T).
- **Residencia en la memoria de vídeo**: un modelo que lleva unos segundos sin verse (más pequeño que medio píxel en pantalla) libera sus mallas y texturas de la GPU y vuelve solo, en segundo plano, en cuanto se acerca; nada visible desaparece. Estadísticas `models_resident` / `models_evicted` (`Graphics.get`).
- Se ajusta con las CVars `render.streaming.AsyncModels`, `UploadMs`, `GpuResidency`, `MinPixels` e `IdleSeconds` (ventana *Variables (CVars) y memoria*, consola o `CVar.set`).

### Gráficos: iluminación, trazado de rayos y agua
- **Escena de rayos completa**: los rayos ven ahora el **terreno** (una malla de hasta 512 × 512 celdas siempre por debajo de la que se dibuja, con el color de sus capas y de la hierba horneado) y los **árboles** de la Vegetación (la malla media de cada especie con sus hojas recortadas, a menos de 350 m). Antes los rayos de la GI y de los reflejos atravesaban el suelo y veían cielo por debajo: en exteriores la luz salía plana y demasiado clara, y bajo las copas no oscurecía. Esculpir o pintar el terreno lo actualiza en su sitio, sin parar la GPU.
- **Sombras del sol por rayos** (con RT): sombra exacta del escenario y del terreno, nítida al pie y difuminada con la distancia (el disco del sol), **también más allá de las cascadas** (una montaña tapa el sol del valle al atardecer). Se combina con las cascadas, que siguen poniendo las de los personajes, la hierba y los árboles que se mecen.
- **Luces locales sin fugas en la luz rebotada y los reflejos por rayos**: cada impacto traza un rayo de sombra a una luz elegida según lo que aporta. Antes la luz de una bombilla atravesaba las paredes.
- **El RT apagado no cuesta nada**: la escena de rayos (BLAS, TLAS, caché de radiancia) se construye solo cuando se activa el trazado o el path tracing y se libera a los 10 s de apagarlo; las imágenes de las sombras por rayos y de la acumulación del path tracing solo ocupan memoria si se usan (antes ~30 + 60 MB a 1440p siempre).
- **Sin tirones con RT**: la TLAS se reconstruye en la GPU dentro del frame (antes paraba la GPU cada vez que algo se movía); las BLAS se construyen en un solo envío y se **compactan** (menos memoria) y los pipelines de rayos se compilan una vez: reconstruir la escena pasa de 1,2 s a 30–130 ms.
- **Oclusión del cielo desde arriba** (sin RT, en *Ajustes de render*): dos mapas de profundidad vistos desde arriba alrededor de la cámara; el sotobosque y lo que está bajo tejados y voladizos ya no recibe todo el cielo aunque lo que lo tapa no salga en pantalla.
- **Bombillas con tamaño**: el *Radio de la fuente* de las luces puntuales y focos ensancha su brillo en las superficies pulidas (un disco, no un punto que parpadea).
- **Sombras suaves del sol en pendientes**: el PCSS compara cada muestra con el plano del receptor; antes la penumbra de un árbol o un tejado sobre una ladera salía más oscura y a manchas.
- **Luz rebotada sin estelas**: si la luz cambia de golpe (se apaga una lámpara, se abre una puerta) la GI se corrige en pocos frames en vez de arrastrar ~33.
- Tonemapper **AgX** (el de Blender 4): respuesta de película, las luces fuertes se desaturan como en una cámara. Lo usan los presets *Realista* y *Ultra realista*.
- **Autoenfoque suave**: la profundidad de campo ya no salta de enfoque; lo sigue como el motor de una lente, con su *Velocidad del autoenfoque*.
- **Árboles mucho más ligeros**: los niveles de detalle medio y lejano dejan de generar ramas más finas que un píxel (el pino pasa de 9.300 a 2.400 triángulos a media distancia y de 3.700 a 670 lejos) y las distancias de detalle se ajustan a la resolución y al presupuesto adaptativo. En el mundo de demo, de 40 a 6 millones de triángulos de vegetación por frame (geometría de 9,6 a 4,1 ms).
- **Agua**: los ríos en cuesta ya no se cortan ni desaparecen al acercarse (la hondura se mide perpendicular a la superficie); los ríos ya no salen blancos enteros ni con dos bandas de espuma en las orillas; la espuma de la costa ya no es opaca ni sigue los polígonos del terreno.
- **Niebla volumétrica más realista**: la densidad por defecto del polvo pasa de 0,02 a 0,004 (con 0,02 todo se veía lechoso). Las escenas guardadas con el valor viejo se actualizan al abrirlas.

### Vegetación realista: árboles y hierba
- **Copas a contraluz**: la luz que atraviesa una hoja sale más clara y amarillenta que la reflejada (transmisión difusa, como una hoja de verdad, además del brillo mirando al sol a través de ella) y la **luz del cielo también atraviesa las hojas**. Las copas vistas desde abajo ya no son siluetas negras. Vale para todo lo *subsurface* (hojas, hierba, piel fina).
- **Hojas sin rayas negras**: la silueta de las hojas de roble y de sauce (y la punta de las frondas de la palmera) daba NaN en su punta; pintaba rayas negras que cruzaban las hojas y, en los mips, ennegrecía las copas lejanas.
- **Cortezas nuevas**: el **roble**, con crestas largas que se separan y se vuelven a juntar, surcos en V y alguna grieta y liquen gris (antes, manchas de musgo verde y liquen amarillo); el **pino**, con placas gruesas y alargadas separadas por fisuras rojizas y escamas por capas (antes, un mosaico como piel de jirafa). Las **ramas finas tienen la corteza lisa**, y el **pino** es anaranjado en la parte alta del tronco y en las ramas, como el pino silvestre. El musgo pasa de verde lima a verde oliva apagado.
- **Pinos y abetos con copa llena**: cada borla del pino es, de cerca, **siete brotes de verdad en 3D** (cepillos de agujas cortos y gordos que salen en todas direcciones de la punta de la ramita: una mata esponjosa, no un abanico plano) y, de lejos, un abanico de brotes que cuesta menos; antes, un brote estrecho por tarjeta y la copa parecía ramas peladas con plumas sueltas. Las ramas del **abeto** son densas y triangulares (antes, peines ralos: parecía seco). Agujas más claras. Las tarjetas de agujas y de hojas de abedul tenían las proporciones del dibujo al revés: salía estrechado sobre la tarjeta (las agujas casi paralelas al brote).
- **Hierba como un prado**: las briznas crecen en **matas** que se abren desde su centro, más altas en el medio y que se mecen juntas; cada mata tiene su tono, el campo tiene **manchas** (frondosas y pobres) y hay puntas secas y alguna brizna de paja. La brizna es casi toda de su color (el *Color base* solo asoma abajo): antes el degradado más la oclusión dejaban el césped casi negro. Translucidez mayor en la punta. Lo escala la *Variación de color*.
- **Texturas de los árboles 3 veces más rápidas** (de 3,6 s a 1,1 s al abrir el editor o el juego): todas las capas a la vez, las cortezas por filas en paralelo, cada hoja recorre solo su caja y las lenticelas del abedul se pintan una a una (antes cada píxel miraba las 340). Mismo resultado, bit a bit.

### Scripts en C++ aislados
- **C++ es el lenguaje de scripting; Lua queda obsoleto** (sigue funcionando en los proyectos que lo usan). El editor crea scripts de C++ por defecto y marca Lua como *(obsoleto)*.
- **Manual en C++**: referencia completa de la API de C++ generada desde las cabeceras del SDK (30 páginas, cerca de 800 funciones y tipos con su firma y descripción: Entity, Scene, Input, Mathf/Vec3/Quat, Mesh, StateMachine, Audio, Network...), *Tu primer script*, ciclo de vida, propiedades y recarga en C++, y los **14 ejemplos en C++** (.h y .cpp), todos compilados con el SDK. La referencia de Lua pasa a *Referencia de Lua (obsoleta)*. La web principal presenta C++.
- C++ alcanza a Lua: **mensajes de la UI** (botones, sliders, casillas y campos) a los scripts de C++ con `on("OnJugar", ...)`/`onMessage`, **`entity.script<T>()`** para usar el script de otro objeto (como `GetComponent<T>()`), y los eventos **`onNetVar`** y **`onOriginShift`**.
- Arreglo: las propiedades de Lua (`entity.text`, `entity.speed`, `mesh.vertices`...) se generaban en C++ como métodos y fallaban; ahora son lectura (`text()`) y escritura (`setText(...)`).
- Scripts de **C++** (clase con `start`, `update`, colisiones... y `CRAMION_SCRIPT(Clase)`), componente **C++ Script** con propiedades. Se compilan solos al guardar (clang++ o Visual Studio) y se recargan en Play; al exportar, la DLL va con el juego.
- Corren en **otro proceso** (`CramionScriptHost.exe`): un puntero nulo, una excepción, una recursión infinita, memoria agotada, `abort()` o un bucle infinito **no tumban el motor**. La Consola da el error con **archivo y línea**, el script se desactiva y el proceso arranca de nuevo para los demás. Tope de tiempo por llamada y de memoria del proceso (Job Object).
- **Toda la API de Lua en C++** (Audio, Scene, Graphics, Navigation, Network, Http, Prefs, Voxel, Weather, XR... y todos los métodos de la entidad), generada desde el motor en `cramion/Api.gen.h` con el tipo dinámico `Value` (números, texto, vectores, entidades, listas, objetos y callbacks), además de llamadas propias rápidas (transformaciones, física, Character Controller, entrada, raycast, tiempo, log, CVars). `Lua::call` llama a cualquier función de Lua. MCP: `cpp_compile`.
- **Compilador incluido**: el editor y el release traen clang++ (llvm-mingw) en `toolchain/`; no hace falta instalar Visual Studio ni LLVM.
- **Como en Unity**: se arrastra el `.cpp` al objeto, al campo *Script* del componente o a *Add Component*; la clase se pone sola (si hay varias, se elige en una lista). Las **`Property<T>`** salen en el Inspector con su control: `bool`, números (con `Range`), texto, `Vec2/Vec3`, `Color`, listas desplegables (`Options` o `enum`), objetos de la escena (`Entity`, con `Requires("Light")`), assets (`Prefab`, `Model`, `Material`, `AnimationClip`...), archivos (`Texture`, `AudioClip`, `SourceFile`...) y listas `std::vector<T>` de todos ellos; con `Tooltip`, `Header` y `Label`.
- **Editor de código con IntelliSense de clangd** para `.cpp`/`.h`: sugerencias (también tras `.`, `->`, `::`), errores y avisos en vivo subrayados, información al pasar el ratón, firma de la función con el parámetro actual e **ir a la definición** (F12 / Ctrl+clic). Se escribe `compile_commands.json` para otros editores.
- Scripts de C++ en **dos archivos**: `Clase.h` (clase y propiedades) y `Clase.cpp` (métodos y `CRAMION_SCRIPT`); se puede arrastrar cualquiera de los dos. Botón **Abrir cabecera (.h) / Abrir .cpp** (Alt+O).
- **Formatear** C++ con clang-format incluido (Mayús+Alt+F), sin mover el cursor; **al guardar** si se activa en la nueva ventana **Editar > Configuración del motor** (estilo Cramion/LLVM/Google/Microsoft/... o el `.clang-format` del proyecto, sangría y largo de línea).
- **Consola C++** propia en el editor de C++: errores de compilación (doble clic va a la línea), `Debug::log` y fallos en Play, CVars/Lua; botón **Compilar** (F7).
- IntelliSense de C++ **completo**: las 351 funciones del motor llevan el **nombre de sus parámetros y su descripción** (al escribir, en la firma y al pasar el ratón), la parte escrita a mano del SDK (Entity, Input, Physics, Time, Scene, Debug, eventos del Script) está documentada, y se ven hasta 200 sugerencias (antes 60).
- SDK de C++: **`Mathf`**, **`Vec3`/`Vec2`**, **`Quat`** y **`Color`** completos como en Unity (lerp, smoothDamp, slerp, lookRotation, perlinNoise...), calculados en el script; clases **`Mesh`** y **`StateMachine`** para mallas por código y máquinas de estados.
- **Nuevo script C++** pide el **nombre** (es el de la clase y de `Nombre.h`/`Nombre.cpp`), avisando si no es válido o ya existe en el proyecto.
- El editor de código **cierra solo** `(` `[` `{` `"` `'` (y `<` de plantillas e `#include` en C++); escribir el que cierra pasa por encima, Retroceso entre `()` borra los dos y Enter entre `{}` baja la llave a su línea.

### Variables (CVars)
- **`CVar<T>`** (bool, int, float, double, texto) como las console variables de Unreal: nombre, límites, descripción y banderas (guardada, solo lectura, truco). Se guardan en `ProjectSettings/CVars.json`.
- Ventana **Variables (CVars) y memoria** (memoria del editor, del equipo, VRAM y del proceso de scripts), comandos en la consola (`nombre valor`, `cvars`, `reset`), Lua (`CVar.get/set/register/list`) y MCP (`cvar_list`, `cvar_set`).

### Arreglos
- Explorador de los editores de código: doble clic en un `.cpp`/`.h` lo abre (antes llevaba al Proyecto porque no se tomaban por scripts). El menú del botón derecho tiene **Buscar este script en el Proyecto**, que lo deja seleccionado y a la vista en el Proyecto.
- **Borrar** desde el Proyecto y desde el explorador de scripts (Lua y C++): ahora se pueden borrar scripts, imágenes, sonidos, shaders, assets y carpetas con contenido (menú o Supr, también varios a la vez). Va a la **Papelera de reciclaje**, cierra sus pestañas y ofrece borrar también el `.h`/`.cpp` de al lado. Antes los assets borrados seguían viéndose en el navegador.
- C++: la lista de sugerencias ya no tiembla al escribir (se filtra al momento y queda fija al principio de la palabra); los errores largos de la barra de estado ya no empujan la ventana.
- C++: el IntelliSense no funcionaba en la pestaña del script (las respuestas de clangd y la compilación al guardar solo se atendían en la pestaña Escena).
- C++: las cabeceras `.h` se analizaban como C en `compile_commands.json`; con errores de compilación ya no se recompila en bucle cada 2 s.
- Modelado: los encabezados de la ventana chocaban con los botones de modo ("conflicting ID" de ImGui).

### Modelado poligonal (como ProBuilder)
- Nuevo componente **Malla editable** (`EditableMesh`): mallas de polígonos (caras de N lados) que se guardan en la escena y se editan en la vista Escena por **vértices, aristas y caras** (teclas 1–4), con clic, caja, rayos X y el gizmo de siempre sobre lo elegido; **Mayús + arrastrar extruye**.
- **16 formas paramétricas**: cubo, plano, cilindro, cono, esfera, icoesfera, toro, tubo, prisma, rampa, escalera (maciza o de losa), escalera curva/de caracol, arco, pared con puerta, habitación y cápsula.
- Operaciones: extruir (grupo o separadas), inset, **bisel** (con esquinas), subdividir, conectar, **insertar bucle**, bucles y anillos de aristas, puentes, rellenar agujeros, unir caras, soldar, colapsar, triangular, separar en objeto, relajar, ruido, **Catmull-Clark**, **espejo con costura**, combinar y **booleanas** (unión, resta, intersección).
- Material por cara (color por hueco o `.crmat`), grupos de suavizado y suavizado automático, **UV por cara** (caja, plana o manual; repetir en metros, encajar o estirar; en el mundo) que no se estiran al mover vértices. Convertir modelos importados en editables, exportar a OBJ.
- Ventana **Modelado**, *GameObject > Malla editable* y MCP: `modeling_create`, `modeling_info`, `modeling_edit`, `modeling_convert`.

### Character Controller
- Nuevo componente **Character Controller** sobre el CharacterVirtual de Jolt: cápsula que choca y desliza, **sube escalones**, respeta la **pendiente máxima**, se pega al suelo al bajar, **sigue a las plataformas** que se mueven, empuja Rigidbody, entra en triggers y da eventos de colisión.
- Modo **Manual** (el `Move` de Unity) o **Integrado** (como el CharacterMovement de Unreal): gravedad, andar/correr/agacharse con aceleración, control en el aire, salto con **tiempo coyote**, **doble salto**, giro hacia donde anda y **teclado relativo a la cámara** (WASD, Mayús, Espacio, C/Ctrl).
- Lua: `entity:move`, `isGrounded`, `setMoveInput`, `jump`, `setCrouch`, `addCharacterVelocity`, `characterState`. *GameObject > Física > Personaje*.

## 1.9.0

### Ambiente y clima
- Nuevo componente **Ambiente** (`Environment`), como Enviro Sky de Unity: un solo objeto lleva el **clima** con transiciones suaves (despejado, nubes, cubierto, niebla, llovizna, lluvia, tormenta, nieve, ventisca...), la **hora y la fecha** (el sol y la luna siguen su recorrido real según la latitud), las **estaciones**, el **viento** global, los **rayos** con sus truenos y el **sonido ambiente**.
- **Lluvia y nieve** que caen de verdad (partículas en la GPU) y **nieve que se acumula** sobre el terreno, los modelos y la hierba, y se derrite dejando el suelo mojado. En otoño la vegetación amarillea y enrojece.
- Conduce lo que ya había (nubes volumétricas, niebla, humedad y charcos, hierba y árboles); funciona en el editor como vista previa. **Ventana > Ambiente (clima y hora)** con los botones de los climas.
- Lua y MCP: `set_weather`, `set_time`, `set_wind`, `lightning_strike`, `get_environment`.

### Océano FFT
- El océano usa ahora **oleaje FFT** (espectro JONSWAP en 4 cascadas de 128 × 128, como Crest), con **viento y fetch** que calculan la altura de las olas, **mar de fondo**, crestas afiladas y **espuma** que dura unos segundos y viaja con la ola. La flotación usa la misma superficie.
- Malla en **clipmap** alrededor de la cámara hasta el horizonte, sin grietas; a lo lejos el mar se ve mate y sin parpadeo.
- **Ríos** con la corriente en dos fases (*flow map*) y rápidos donde hay desnivel. **Bajo el agua**: absorción y luz dispersada, cáusticas, rayos de sol, partículas en suspensión, el menisco en la línea del agua y la superficie vista desde abajo con la ventana de Snell.

### Fuego
- Nuevo componente **Fuego** (`Fire`): **incendios que se propagan** por la hierba y el bosque, más rápido cuesta arriba y a favor del viento; los ríos, los lagos y la roca los frenan. Detrás quedan brasas, humo y el **suelo carbonizado** (terreno, modelos, árboles y hierba quemada).
- **Llamas y humo volumétricos**: lenguas de fuego que suben y una **columna de humo** que sube recta y el viento va tumbando con la altura, iluminada por el sol, el cielo y el resplandor de las llamas. Luces que parpadean iluminan los alrededores.
- El combustible sale de las capas del terreno. Lua y MCP: `fire_create`, `fire_ignite`, `fire_extinguish`, `fire_state`.

### Líquidos
- **Líquidos de partículas en la GPU**, como Obi Fluid o FleX: **agua, miel, lava, barro, sangre, aceite, ácido** y uno personalizado, con su viscosidad, cohesión y densidad. Componentes **Mundo de líquidos**, **Emisor** (grifo, caja, esfera) y **Desagüe**.
- Chocan con los colliders y el terreno, **empujan a los Rigidbody** (flotan según su densidad y los arrastra la corriente) y se dibujan como una **superficie continua** con refracción, absorción de color, reflejos, espuma y emisión (lava).
- **GameObject > Efectos > Líquidos** con un tanque de demostración. Lua (`Fluid`) y MCP: `fluid_create`, `fluid_spawn`, `fluid_state`, `fluid_clear`.

### Máquinas de estados (IA)
- **Máquinas de estados** como los State Graphs de Bolt: la IA se dibuja como un **grafo** de estados unidos por transiciones con condiciones (variables, triggers, temporizadores o una expresión Lua); en cada estado se programa en Lua solo lo que hace (`OnEnter`, `OnUpdate`, `OnExit`). Variables en una **pizarra** con tipo, propias de cada objeto.
- Se editan en su **propia pestaña a toda la ventana**, como los scripts. En Play se ven **en vivo**: el estado activo se ilumina, la última transición parpadea y las condiciones dicen si se cumplen; guardar recarga en caliente.
- Componente **StateMachine**, plantilla **IA con máquinas de estados** (enemigos que patrullan, persiguen, atacan, huyen y vuelven) y MCP: `create_state_machine`, `get_state_machine`, `update_state_machine`, `assign_state_machine`, `state_machine_debug`.

### Editor
- **Tema nuevo**: negros en capas, texto blanco, **rojo** para lo principal y la selección y **amarillo** para avisos.
- **Inspector rediseñado**: cada componente en una tarjeta con su icono, **buscador de propiedades**, menú ⋮ con **Copiar / Pegar valores**, presets y quitar, campos de referencia con el tipo de asset y ejes X/Y/Z de color.

### Corregido
- El Inspector dejaba **filas y cabeceras invisibles** (se veían huecos): el borde de las tarjetas, con esquinas redondeadas parciales, tapaba el panel.
- Los líquidos se veían como **bolitas** de cerca y con rayas en los bordes: suavizado en dos rondas con el radio en metros.
- El fuego se veía como un **bloque cortado**: las llamas eran un muro opaco del tamaño de la zona y el humo una losa naranja con bordes rectos.
- El humo salía **en diagonal hacia un lado** en vez de subir: ahora sube recto cerca del fuego y se tumba poco a poco.
- El color de los líquidos dejaba una **mancha por partícula**: el grosor y el material se suavizan con el mismo radio que la superficie.
- Un error de Lua dentro de un estado marcaba la **línea equivocada** (la del *traceback*, no la del error).
- El editor se **colgaba al salir del modo cine** (MCP `cinema`): el tamaño de la ventana se cambia ahora entre frames.

## 1.8.0

### Generador de terreno
- **Ventana > Generador de terreno**: un mundo entero en un paso, calculado en segundo plano (barra de progreso y *Cancelar*). Una isla de 2 km con 1025 vértices por lado tarda menos de un segundo.
- Formas: **isla, archipiélago, continente, cordilleras y cañones**. Relieve con fBm deformado (*domain warping*), crestas (*ridged multifractal*), colinas, mesetas y terrazas, y costa irregular.
- **Erosión** térmica (desmoronamiento por encima del ángulo de reposo) e **hidráulica por gotas** (Beyer/Lague), repartida en hilos: cauces, abanicos y sedimentos.
- **Agua**: océano, **ríos** que nacen arriba y bajan siguiendo el terreno hasta el mar (*priority-flood* y acumulación de flujo), con su cauce excavado, y **lagos** en las cuencas. Se crean como `WaterBody` normales (Océano, Río N, Lago N).
- **8 capas** pintadas por reglas (hierba, hierba seca, tierra, roca, arena, grava, nieve y barro) según la altura, la pendiente, la humedad y los sedimentos, con **texturas PBR procedurales** (color y normal) en `Assets/Terrains/Texturas`.
- Vegetación, hierba y aldea opcionales. La cámara del editor y la del juego alargan su distancia de dibujado según el tamaño del mundo (antes el terreno lejano desaparecía a 500 m).
- MCP: `generate_terrain` (todos los parámetros, más `houses`) y `ground_height`.

### Hierba en la GPU
- Nuevo componente **Grass** en el terreno: millones de briznas (hasta 3 millones) sin mallas. Un *compute shader* recorre una rejilla fija al mundo alrededor de la cámara, recorta por la vista y reparte en dos listas: **cerca con 7 tramos y lejos con 3** (más anchas y menos).
- Briznas con **perfil de hoja**, normales redondeadas, **matas** (las vecinas se parecen), rachas de viento que recorren el campo y **translucidez** a contraluz (Disney *subsurface*). La capa seca las amarillea.
- **Reacciona a la física**: los `Rigidbody` no estáticos cercanos (los 32 más próximos, hasta 120 m) la apartan y la aplastan.

### Árboles procedurales
- Los árboles de `Foliage` ya no son *low poly*: se generan como un SpeedTree sencillo, con **tronco y ramas de verdad** (hasta 3 niveles, filotaxia de 137,5°, gravedad, fototropismo y torsión), **racimos de hojas** con normales esféricas y translucidez, y **3 LOD** del mismo esqueleto.
- 6 especies (**pino, abeto, roble, abedul, palmera y sauce**); en *Especies* se elige cuál es cada una de las tres de la mezcla, su semilla, altura, hojas, ramas y lo torcidas que son.
- Texturas procedurales: **corteza de placas** (Voronoi estirado con surcos, fibras y musgo), abedul, **ramitas con 60-90 hojas pequeñas**, agujas y frondas, con mips que conservan la cobertura del alfa. Sombras con recorte por alfa.
- **No crecen en el agua**: se quitan del cauce y la orilla de los ríos y de lo que queda bajo el nivel de los lagos.

### Casas y cabañas procedurales
- **Ventana > Generador de casas**: **cabaña de troncos** (troncos redondos cruzados en las esquinas), **cabaña de tablas**, **casita de piedra** y **casa de campo** de dos plantas. Estilo, semilla, medidas, plantas, pendiente del tejado, alero, ventanas, porche con barandilla y escalones, chimenea y contraventanas.
- **Aldeas**: busca un sitio llano y seco del terreno (fuera de ríos, lagos y mar), reparte las casas alrededor de una plaza con la puerta hacia ella y abre claros en la vegetación. También desde el generador de terreno (apartado *Aldea*).
- **Para el juego**: 1.000-6.000 triángulos por casa con LOD automáticos; 9 materiales `.crmat` compartidos por todas (texturas PBR con altura para el parallax, creadas una vez en `Assets/Casas/Texturas`); las casas iguales son instancias del mismo modelo.
- Cada casa tiene los hijos **Casa** (`MeshCollider`) y **Puerta** (`BoxCollider`, con el origen en la bisagra: se abre girándola en Y desde Lua).
- MCP: `generate_house` (estilo, medidas, posición y giro, o `village` para una aldea).

### Agua
- El efecto de **bajo el agua** funciona con **todos los tipos**: océano, lagos y ríos. Solo se activa donde hay agua de verdad (dentro del lago, con el suelo por debajo de la superficie y la cámara por encima del fondo); en los ríos usa la superficie del punto donde está la cámara.

### Web y documentación
- **Documentación rediseñada** con el estilo de shadcn/ui: cabecera fija, menú lateral por secciones (en el móvil, un panel deslizante), buscador tipo *Command* con <kbd>Ctrl K</kbd> o <kbd>/</kbd>, "En esta página", migas de pan, tablas y bloques de código con botón de copiar, **modo claro y oscuro** y portada con tarjetas por sección.
- **Web nueva** con el mismo estilo: características en tarjetas, novedades de la 1.8 con capturas y las versiones anteriores en desplegables, y menú para el móvil.
- **Responsive** arreglado en la web y en el manual: nada se sale de la pantalla en el móvil.
- **Donaciones** con PayPal (https://paypal.me/evan2025) en la cabecera, en el menú lateral y en cada página del manual, y en la web.
- Nueva página del manual: **Mundo procedural**.

### Corregido
- Los troncos de los árboles se veían **negros con un borde brillante**: la normal de la corteza se invertía según la cara del triángulo. Las copas brillaban todas igual: menos translucidez y oclusión en el interior y la parte de abajo.

## 1.7.0

### Materiales de Disney
- **Modelo de Disney** (Burley 2012, *Physically Based Shading at Disney*, y 2015 para la transmisión), común al raster (`lighting.frag`) y al path tracing (`disney_brdf.glsl`).
- **Difuso de Burley** en todos los materiales, en lugar de Lambert: retro-reflexión en lo rugoso y bordes más oscuros en lo liso.
- Nuevo apartado **Modelo (Disney)** en el editor de materiales, con un modelo por material (como los *Shading Models* de Unreal):
  - **Barniz** (clearcoat): segunda capa especular dieléctrica con su rugosidad y su propio reflejo del entorno.
  - **Tela** (sheen): brillo de los bordes, con tinte del color; también con la luz del cielo.
  - **Piel / cera** (subsurface): difuso de Hanrahan-Krueger de Disney y **translucidez** a contraluz del sol, de las luces puntuales y de los focos. La sombra que se aplica es la de la cara de atrás a su **grosor**: una hoja fina brilla; un muro no deja pasar luz.
  - **Anisótropo**: GGX anisótropo con su visibilidad (Heitz) y el reflejo del entorno estirado (normal doblada), en la dirección de la tangente girada por el material.
  - **Transmisión** (vidrio, material transparente): refracción por **IOR**, **grosor**, tinte por color y **esmerilado** por rugosidad (12 muestras), en vez de mezclar por alfa.
  - **Tinte especular** de Disney en todos los modelos que lo admiten.
- G-buffer con un quinto destino (RGBA8: modelo y 3 parámetros); la dirección del anisótropo se guarda como ángulo sobre una base de la normal (Duff 2017).
- `.crmat`: `shading` y sus parámetros (`clearcoat`, `sheen`, `subsurface`, `translucency`, `anisotropy`, `ior`...). MCP `create_material` con los mismos campos. Se cambian en vivo.

### Corregido
- Error de validación de Vulkan de los mesh shaders de la 1.4 (`LocalSizeId` sin `maintenance4`).

## 1.6.0

### Relieve teselado
- Nuevo **Modo** del relieve en el editor de materiales: **Parallax** (como hasta ahora) o **Teselación**. Con teselación la malla se subdivide en la GPU (`skinned.tesc`/`.tese`) y cada vértice sube por su normal lo que dice el mapa de altura: silueta, sombras y oclusión reales.
- Cuánto se parte cada borde depende de los píxeles que ocupa (un vértice cada ~10 px), hasta la **Densidad** del material (1..64, 16 por defecto): de lejos casi no cuesta. Los parches fuera de la vista no se teselan. Los bordes compartidos se parten igual: sin grietas en mallas con normales suaves.
- **Sombras teseladas** del sol (cascadas) y de las luces locales, con el mismo reparto que ve la cámara (`skinned_shadow.tesc`/`.tese`).
- El relieve sube hacia fuera: la malla original queda debajo y el trazado de rayos no se tapa a sí mismo. Las cajas del culling crecen lo que sube el relieve.
- Sin normal map ni bump, en modo teselación la altura también hace de normal map. Si la GPU no tiene teselación, esos materiales usan el parallax.
- `.crmat`: `relief` (`parallax`/`tessellation`), `tessellation_density`, `parallax_shadows`. MCP `create_material` con los mismos campos.

### Parallax
- **Auto-sombra** (casilla en el material, activada por defecto): desde el punto que encuentra el parallax se traza hacia el sol, y las piedras que sobresalen dan sombra a las de al lado. Se guarda en el G-buffer junto a la metalicidad y solo afecta a la luz del sol.
- Los **shaders propios** (`.crshader`) con mapa de altura tienen el mismo parallax y la misma auto-sombra que el material estándar (código común en `parallax_common.glsl`).

### Donaciones
- Botón **Donar con PayPal** en el Hub (y tarjeta en *Aprender*) y en la web (menú, descarga, pie y manual): https://paypal.me/evan2025.

## 1.5.0

### Licencia
- **Nueva [Licencia del Motor Cramion](LICENSE)** en lugar de la MIT. Hacer juegos con Cramion y venderlos sigue siendo **gratis y sin regalías**; lo que ya no se permite es **vender o revender el motor, el editor o su código** (solos o en packs), resubir el editor a otras webs, quitar los créditos o hacerlo pasar por otro motor.
- **Código fuente bajo licencia**: deja de ser público. Compilarlo, modificarlo o usarlo requiere una licencia de código fuente, que se pide por correo a tupapienrakion1234@gmail.com. Para hacer juegos no hace falta: basta con el zip.
- **También la 1.4 y las anteriores** se distribuyen desde el 30 de septiembre de 2026 solo con esta licencia. Quien ya tuviera una copia con MIT la conserva, pero solo si mantiene intactos el copyright y la licencia; quitar los créditos deja la copia sin permiso.
- **[TRADEMARK.md](TRADEMARK.md)**: el nombre y el logo de Cramion solo se usan para el motor oficial y para decir "Hecho con Cramion Engine".
- **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)** con todas las librerías de terceros y sus licencias; viaja en el zip junto a `LICENSE` y `TRADEMARK.md`.
- Web y manual: página **Licencia**, sección **Código fuente** en lugar de *Compilarlo*, y aviso de que la única descarga oficial es la de la web.
- Hub y actualizador: *Novedades* abre la web en vez de GitHub, y la tarjeta *GitHub* pasa a ser *Licencia*.

## 1.4.0

### DataPacks (como los AssetBundles de Unity)
- **Escenas enteras y objetos** con todo lo que usan (modelos, materiales, texturas, prefabs, scripts, sonidos, animaciones, shaders, terrenos, interfaces...) en un solo archivo `.datapack`, **sin el ejecutable**: niveles descargables, DLC, mods, skins, vehículos o personajes que se reparten aparte del juego.
- **Archivo > Exportar escena como DataPack...** y **clic derecho en un objeto de la Jerarquía > Empaquetar y exportar como DataPack...** (el objeto con sus hijos se guarda como prefab y se empaqueta). La ventana deja mezclar escenas y objetos, elegir nombre y carpeta, y exporta **en segundo plano con barra de progreso y Cancelar**, como *Exportar juego*.
- Las dependencias se buscan solas, recursivamente: por los UUID de los assets y por las rutas que nombran los componentes y los scripts Lua (`"Sonidos/disparo.wav"`, `Scene.load("Nivel2")`...). Lo que no se usa no entra.
- Lua: `DataPack.loadScene("Nivel2")`, `DataPack.instantiate("Vehiculos", "Deportivo", Vec3(0, 1, 5))`, `DataPack.load`, `DataPack.info` (sin montar), `DataPack.unload`, `DataPack.list`, `DataPack.isLoaded`. El paquete se busca junto al juego, en `DataPacks/` o por ruta.
- Al montarse **nunca sobrescribe** los archivos del juego; en el editor se quita al parar Play (el proyecto queda como estaba) y en el juego al cerrarlo. Si se cerró de golpe, se limpia al volver a abrir.
- MCP: herramienta `export_datapack` (escenas, prefabs o una entidad; `async` para verlo con la barra de progreso). Manual: *DataPacks (bundles)*.

### Editor
- **Al dar Play**: flecha junto a *Paso* para elegir, como en Unity, si se salta a la pestaña **Juego** o se queda en la vista actual. Se recuerda entre sesiones.
- **IntelliSense** completado: `DataPack`, `Screen` y `XR` entre las globales con su ayuda, `Input.getActions`, `Input.isActionOngoing`, `Input.clearMappingContexts`, `Mathf.negativeInfinity` y `Scene.instantiate` con prefabs por ruta.

### Sombras por rayos de las luces locales
- Con el trazado de rayos activado, las **luces puntuales y los focos proyectan sombras trazadas** contra la escena real (`rt_shadows.comp`): en cada píxel, las 4 luces que más le aportan. Vale para **todas** las luces locales con sombra, no solo las 8 puntuales y 8 focos que tienen mapa de sombras.
- **Radio de la fuente** nuevo en el componente Light (0,05 m por defecto): bombilla pequeña = sombra nítida; lámpara grande = penumbra que se ensancha con la distancia.
- Los personajes animados, el terreno y los vóxeles siguen con los mapas de sombras; se usa la más oscura de las dos. Coste medido: ~0,5 ms con 16 luces (RTX 4060 Ti).

### Trazado de rayos de las GPUs actuales
- **Opacity micromaps** (`VK_EXT_opacity_micromap`): el alfa del follaje recortado se hornea en la GPU (`rt_omm_bake.comp`, 256 microtriángulos por triángulo) dentro de las estructuras de rayos. Donde la hoja es opaca o el hueco transparente seguro, el hardware decide sin ejecutar el shader; lo dudoso lo sigue probando el shader, así que la imagen no cambia (comprobado: diferencia media < 1/255 en reflejos de espejo). `CRAMION_NO_OMM=1` lo desactiva.
- **Shader Execution Reordering** (`VK_EXT_ray_tracing_invocation_reorder`): path tracing con pipeline de rayos (`path_trace.rgen`, any-hit para el alfa) que reordena los hilos por material antes de sombrear. **Opcional** (`CRAMION_SER=1`): con el sombreado del motor medí 0,31 ms por muestra con el compute de siempre, 0,37 con pipeline de rayos y 0,48 con SER (RTX 4060 Ti), así que por defecto sigue el compute.
- Detección de micromaps, pipeline de rayos, SER y mesh shaders al crear el dispositivo (se ve en la consola).

### Mesh shaders (`VK_EXT_mesh_shader`)
- Cada clúster de los escenarios se parte al cargar en **meshlets** de hasta 64 vértices y 124 triángulos (meshoptimizer), con su esfera y su cono de normales, y se detecta si la malla es **cerrada** (cada arista entre dos triángulos, soldando las costuras).
- **Sombras del sol por meshlets** (`shadow_meshlet.task/.mesh`): la GPU descarta los meshlets fuera de cada cascada y, en mallas cerradas, los que miran en contra de la luz (la profundidad del mapa no cambia). Lo recortado por alfa y las luces locales siguen como antes. Medido en el proyecto *minecraft* en Play (RTX 4060 Ti): sombras 10,6 → 9,5 ms, de 56 a 61 FPS.
- **Geometría por meshlets** en mallas cerradas (`gbuffer_meshlet.task/.mesh` + el fragment shader de siempre): usa los clústeres visibles que ya decide el culling en GPU (frustum y oclusión Hi-Z en dos fases) y descarta por meshlet lo que queda fuera o de espaldas. Las mallas abiertas (hierba, follaje) siguen por el camino de siempre: ahí los meshlets no ahorraban nada.
- Misma imagen con y sin (comprobado píxel a píxel). `CRAMION_NO_MESH=1` los desactiva.

### Corregido
- **Plano lejano de la cámara**: cambiar *Far* (y *Near*) en el componente Camera no hacía nada; ahora recorta la vista del juego y la de las cámaras con Render Texture.
- **Visión nocturna**: lo que ilumina una farola se descoloraba al apartar la vista de la bombilla o al alejarse (se aplicaba a la imagen final según la luz de cada píxel). Ahora se aplica en la iluminación solo a la luz de la luna y del cielo nocturno, con la fuerza que marca la hora: farolas, antorchas y focos conservan su color siempre.

## 1.3.0

### Iluminación de día y de noche
- **Visión nocturna** (efecto Purkinje): con poca luz el ojo ve con los bastones, que no distinguen colores y son más sensibles al azul. Lo que solo ilumina la luna se vuelve gris azulado; lo que alumbra una farola o una antorcha conserva su color. Ajuste *Visión nocturna* (0..1) en el PostProcessing, grupo *Exposición* (1 por defecto; de día no cambia nada).
- **Cielo nocturno** nuevo: luna con mares, cráteres, oscurecimiento del borde y halo en la bruma; estrellas en dos capas (pocas brillantes, muchas tenues) con el color de su temperatura; Vía Láctea tenue con nubes de polvo. La luna tapa las estrellas de detrás.
- **Luz de la luna** más tenue (0,35 → 0,22 del sol del motor) y casi blanca, y ambiente nocturno menos saturado: el azul lo pone la visión nocturna.
- Salida con la **curva sRGB exacta** en vez de una gamma 2.2: sombras más profundas, no lavadas.
- **Luces dentro de su lámpara**: el plano cercano de las sombras de luces puntuales y focos pasa de 5 a 20 cm (el de Unity). Una luz puesta dentro de la bombilla o del poste de una farola quedaba tapada por ellos y solo alumbraba por las rendijas.

### Sombras más rápidas
- Los **personajes animados** ya no obligan a redibujar cada frame las cascadas lejanas del sol (las que cubren todo el mapa): en una escena con mucha hierba, Play pasó de 39 a 58 FPS (sombras de 18 a 10 ms).
- **Caché de lo estático** en las cascadas (como los *cached shadow maps* de Unreal): lo estático se dibuja por turnos en una copia y cada frame solo se añaden los personajes animados encima. Hasta mapas de 4096.

### Terminal con IA en el editor
- **Ventana > Terminal (IA)**: consolas de Windows de verdad (ConPTY) dentro del editor, con pestañas, colores, historial, selección y copiar/pegar. Mientras escribes ahí, los atajos del editor no se disparan.
- Botón **Claude Code**: lo abre en la carpeta del proyecto y ya conectado al servidor MCP del editor (sin tocar la configuración global de Claude). También PowerShell, CMD, Codex, Gemini CLI e *Instalar Claude Code*.
- MCP: `set_gizmo` con `show_gizmos` (capturas limpias de la vista de escena) y `performance_stats` con la exposición y la luminancia de la escena.

### Escalado
- **AMD FSR 3.1** y **NVIDIA DLSS 4** (modelo transformer), marcados *(INESTABLE)*. El contexto ya no se rehace cada vez que el presupuesto adaptativo cambia la resolución (daba tirones y más lag); al elegirlos pasan a *Calidad* (en *Nativa* solo hacen antialiasing y cuestan FPS). Solo ganan FPS si la escena depende de la resolución.
- Cambiar la resolución interna rehace solo los destinos de render, no la swapchain.

## 1.2.0

### Input Actions (como el Enhanced Input de Unreal)
- **Archivo > Entrada del proyecto**: acciones con tipo de valor **Bool, Axis1D (float), Axis2D (Vec2) y Axis3D (Vec3)** y **varios contextos** (configuraciones) que asignan a cada acción muchas teclas, botones del ratón, del mando, sticks o el joystick táctil. Se guarda en `ProjectSettings/InputActions.json`.
- **Modificadores** por tecla y por acción: Negate, Swizzle (YXZ, ZYX, XZY...), Dead Zone (radial o por eje) y Scale. **Triggers**: Down, Pressed, Released, Hold, Hold And Release, Tap, Pulse y Chord, con eventos started / ongoing / triggered / completed / canceled.
- Contextos con **prioridad**: el de más prioridad se queda las teclas compartidas. Se activan y quitan en el juego.
- Pestaña **Depurar** en Play con el valor y el estado de cada acción; botón para asignar una tecla pulsándola.
- Lua: `Input.getAction`, `Input.getActionState`, `Input.isActionTriggered`, `Input.wasActionStarted/Completed/Canceled`, `Input.bindAction`, `Input.addMappingContext`, `Input.removeMappingContext`, `Input.rebind`, `Input.saveBindings`, `Input.resetBindings`, `Input.getBindings`, `Input.anyKeyPressed` (menú de opciones de controles).
- Configuración por defecto: Move, Look, Jump, Sprint, Fire, Aim, Interact, Zoom (contexto Default) y Fly (contexto Vuelo). Manual: *Input Actions*.

### Realidad virtual (OpenXR)
- **Juegos en VR con cualquier casco de PC** por OpenXR: SteamVR (Index, Vive, Pico), Meta Quest por Link/Air Link, Windows Mixed Reality, Varjo... Cada ojo con todo el render del motor; la ventana hace de espejo. Sin casco, el juego arranca normal.
- **Configuraciones de compilación > Realidad virtual (OpenXR)** para el juego exportado y **Editar > Play en realidad virtual** para probar en el editor.
- **XR Origin** y **XR Controller** (como en Unity): *GameObject > Realidad virtual > XR Origin* crea el rig con la cámara (la mueve el casco) y las dos manos. Origen de seguimiento suelo (de pie) u ojos (sentado). Sin rig, cualquier escena se ve en VR desde su cámara principal.
- Los mandos en **Input Actions** (`XR Left Stick`, `XR Right Trigger`, `XR Right Primary`...), ya puestos en las acciones por defecto: un juego hecho con acciones funciona en VR sin tocar código. Perfiles: Meta Touch, Index, Vive, WMR y el genérico.
- Lua: tabla **`XR`** con cabeza, mandos (mano y puntero), `getAimRay`, gatillo, agarre, stick, botones, `vibrate`, origen de seguimiento. Manual: *Realidad virtual (XR)*.

### Telas (Cloth)
- Componente **Tela (Cloth)**: simulacion de tela con los soft bodies de Jolt. Cuelga, se arruga, ondea con **viento y rachas** y **choca con colliders y rigidbodies** (y los empuja). Particulas fijadas a la entidad (borde de arriba, esquinas, borde izquierdo, centro) que la siguen al moverla; rigidez, resistencia a doblarse, masa, friccion, grosor e iteraciones.
- Se dibuja con el skinning por GPU (una particula = un hueso): material .crmat del Mesh Renderer o color propio, doble cara, sombras, motion blur y culling con la caja real de la tela.
- *GameObject > Fisica > Tela: cortina / bandera / sabana que cae*. Lua: `entity:resetCloth()`, `entity:addClothImpulse(Vec3)` y los campos con `setField("Cloth", ...)`.

### Cuerpos blandos (gelatina)
- Componente **Cuerpo blando (gelatina)** (`SoftBody`): esfera o cubo blando simulado con Jolt, con **presion interna** que conserva el volumen. Cae, rebota, se aplasta, tiembla y vuelve a su forma; choca con colliders y rigidbodies y los empuja. Firmeza, presion, frenado, rebote, friccion, masa y resolucion.
- La entidad sigue al centro del cuerpo (scripts y camaras). Se dibuja con el skinning por GPU como las telas, con el .crmat del Mesh Renderer o su color.
- *GameObject > Fisica > Cuerpo blando: gelatina (cubo) / pelota*. Lua: `entity:addSoftBodyImpulse(Vec3)`, `entity:resetSoftBody()` y `setField("SoftBody", ...)`.

### Editor de scripts
- **IntelliSense completo**: la API sale del propio motor (todas las tablas y funciones, también `XR` y `Screen`), sabe el tipo de cada expresión (entidades, `Vec3`, `Quat`, mallas, choques de `Physics.raycast`) y lo sigue por las variables del script, y dentro de los textos sugiere lo del proyecto: componentes y sus campos, acciones y contextos de entrada, teclas, tags, objetos, escenas, prefabs, sonidos, materiales y botones de VR. Firma de la función con el argumento actual resaltado.
- Corregido el **temblor al escribir**: el texto coloreado se dibujaba un frame tarde respecto al cursor; el scroll ya no salta al añadir líneas al final y el cursor no parpadea mientras escribes.

## 1.0.0

### Android
- **Exportar a Android**: en *Configuraciones de compilación*, *Plataforma: Android*. Sale un **APK** para instalar directamente, un **AAB** para Google Play, o los dos, y con **OBB** si los assets van aparte (`main.<versión>.<paquete>.obb`). Todo con las herramientas del Android SDK, sin Gradle ni Android Studio abierto.
- Configurable: paquete, código de versión, Android mínimo y objetivo, orientación inicial, permisos (Internet, vibrar, micrófono), icono con sus 5 densidades, firma con tu keystore (o una clave de depuración que se crea sola) y perfil móvil (calidad inicial y FPS objetivo con el presupuesto adaptativo).
- **Exportar e instalar**: lo instala por USB o en el emulador con adb, sube el OBB y abre el juego.
- El juego en el móvil es el mismo reproductor: render Vulkan 1.3, física, Lua, audio, interfaz, red y `Http` (con la pila TLS de Android). Se pausa y vuelve de segundo plano sin perder nada; los logs van a `logcat`.
- Los shaders propios (`.crshader`) se precompilan al exportar (en el móvil no hay compilador).
- El motor compila el runtime de Android solo si está instalado el Android NDK (`CRAMION_ANDROID`), y el zip lo trae listo.
- Funciona en **GPUs de móvil sin `drawIndirectCount` ni `multiDrawIndirect`** (Mali y muchas Adreno): el culling en GPU dibuja entonces comando a comando. Probado en una tablet con Mali-G52.
- **Perfil móvil**: según la calidad elegida se apagan los efectos que un móvil no aguanta (motion blur, profundidad de campo, volumétrica, GI y reflejos de pantalla, nubes en Baja/Media) aunque la escena los pida, y el cielo y el IBL se recalculan cada 8 frames.
- **Arranque rápido**: los assets se leen directamente del APK (sin copiarlos fuera) y se descomprimen en paralelo con todos los núcleos: 46 MB en medio segundo en una tablet de gama media. La descompresión en paralelo también acelera el primer arranque en Windows.
- Si el móvil no tiene Vulkan 1.3 el juego lo explica en el log (qué le falta) y se cierra limpio en vez de fallar.

### Controles táctiles (como el Touch Interface de Unreal)
- **Archivo > Controles táctiles**: joystick que aparece donde se apoya el pulgar, zona para mirar arrastrando, botones que pulsan teclas o el ratón (Saltar = Espacio, Disparar = Mouse0...). Se colocan arrastrándolos sobre una vista previa del móvil y se guardan en el proyecto (`ProjectSettings/TouchInterface.json`).
- Un script hecho para teclado y ratón funciona sin cambios: el joystick mueve `Horizontal`/`Vertical`, arrastrar es `mouseDelta`, un toque corto es un clic.
- Los botones de la interfaz (Canvas) tienen prioridad sobre el joystick.
- Botón **Táctil** en la vista Juego: se prueban en Play con el ratón como dedo.
- Lua: `Input.setTouchControls`, `Input.setTouchButton(texto, visible)`, `Input.setTouchJoystick`, `Input.setTouchLook`, `Input.touchCount`, `Input.getTouch`, `Input.isMobile`, `Input.vibrate`.

### Mando y pantalla
- **Mando** (Bluetooth o USB en Android): `Input.getGamepadButton`, `Input.getGamepadAxis`, `Input.isGamepadConnected`; el stick izquierdo y la cruceta mueven `Horizontal`/`Vertical` y el derecho mira.
- **Orientación desde Lua**: `Screen.setOrientation("auto" | "landscape" | "portrait" | "landscape_fixed" | "portrait_fixed")`, y `Screen.width`, `Screen.height`, `Screen.orientation`.

### Render
- Preset de post-procesado **Ultra realista**: todos los efectos prendidos con valores de cámara real (GI, reflejos, SSAO, volumétrica, bokeh, motion blur y LOD casi sin error).
- **Los cambios de ajustes gráficos se aplican al momento**: al cambiar la calidad, activar un efecto, las sombras, el trazado de rayos o un preset, el presupuesto adaptativo devuelve lo que había bajado y vuelve a medir. Antes había que reiniciar el motor.

### MCP
- Herramientas `export_game` (Windows o Android, e instalar) y `export_status`.

### Corregido
- **Cierre del editor y del juego con error** en el driver: un pase de las sombras de las nubes se liberaba después del dispositivo.

## 0.8.6

### Corregido
- La 0.8.5 se **cerraba al abrir y al cerrar el editor** (error en `nvoglv64.dll`, el driver de NVIDIA). Al subir el máximo de imágenes de decal a 32, dos listas internas seguían siendo de 8 y se escribía fuera de ellas al arrancar. Si la 0.8.5 no te abre, descarga la 0.8.6 a mano desde la página de descargas.

## 0.8.5

### Luces
- Con **más luces que huecos** (32 puntuales y 8 focos a la vez) se dibujan las que más cuentan para la cámara: las cercanas y las de mucho alcance. Antes se quedaban las primeras de la Jerarquía y, en un mapa grande, las salas del final se veían a oscuras aunque fueran las únicas a la vista.
- Una luz **apagada** (intensidad 0) ya no ocupa hueco: se pueden tener muchas luces apagadas por la escena y encenderlas por script sin que otras desaparezcan.

### Decals
- Hasta **32 imágenes de decal distintas** en una escena (antes 8). Con más, las que no cabían salían como una mancha gris borrosa.

## 0.8.0

### Agua
- Las **olas de detras ya no se ven delante**: el agua guarda su propia profundidad (una copia de la de la escena mas las olas), asi que cada cresta tapa lo que tiene detras. Antes solo se probaba contra la escena y las olas se dibujaban en el orden de los triangulos.
- **Borreguitos**: con oleaje, las crestas mas altas y comprimidas rompen en espuma a manchas, y la espuma se queda un poco en la cara de atras de la ola.
- A lo lejos el rizado fino se convierte en un reflejo suave en vez de rayas de "metal cepillado" a ras de agua.

### Iluminacion
- **Sombras del sol con penumbra real** (PCSS, como las de Unreal y HDRP): el sol mide 0.53 grados, asi que la sombra es nitida al pie de un objeto y se suaviza con la distancia a lo que la proyecta (la copa de un arbol, un tejado, un voladizo). En las cascadas cercanas; las lejanas siguen con su filtro.
- **Cielo cubierto**: con muchas nubes la luz ambiente del cielo pasa del azul del cielo despejado a un gris neutro, como en un dia nublado.

### Nubes
- Nubes volumetricas nuevas: un **mapa de clima** reparte claros y masas por el cielo (ya no es un manto uniforme), cada zona tiene su **tipo** (estratos bajos y planos, cumulos, cumulonimbos que suben como torres), bordes mas finos cerca con una erosion que se retuerce, cimas que van por delante con el viento y formas que cambian despacio.
- **Sombras de las nubes** sobre el suelo: sus sombras recorren el terreno con el viento (componente Sky: *Sombras en el suelo* y su fuerza).
- Todo se ajusta en el componente **Sky**: cobertura, densidad, tipo, altura, grosor, velocidad y direccion del viento.
- Rayo adaptativo: pasos largos por el aire y finos dentro de la nube; el horizonte ya no se ve a trozos.

### Animacion mas realista
- **Transiciones inerciales** (como el nodo Inertialization de Unreal): al cambiar de estado el cuerpo pasa a la animacion nueva conservando el impulso de cada hueso, sin las poses que flotan del fundido cruzado. Es la mezcla por defecto; en cada transicion se puede elegir *Fundido cruzado*.
- **Continuar el ciclo** en una transicion: el estado nuevo sigue en el mismo punto del ciclo (andar -> correr con el mismo pie delante).
- Sin controlador, cambiar de clip (Lua `entity:play`) tambien es suave: *Suavizado* en el Animator.
- **Pies bloqueados** en el IK (anti-patinaje): el pie que la animacion apoya se queda clavado en el suelo hasta que la animacion lo levanta, aunque el personaje avance algo mas o menos que el clip o gire en el sitio.
- La plantilla *Tercera persona avanzada* los usa, y se inclina al arrancar, frenar y girar.

### Presets
- **Presets de componentes** (como los de Unity): clic derecho en un componente > *Presets*, o el boton *Presets...* del Post-procesado. Aplicar uno o guardar los valores actuales como preset del proyecto (`Assets/Presets/<Componente>/*.crpreset`), a uno o a varios objetos.
- El Post-procesado trae presets de fabrica: Realista, Cinematografico, Dia soleado, Atardecer, Noche de luna, Terror, Tormenta, Invierno, Retro (VHS / PSX) y Blanco y negro. En un volumen se conservan su forma, tamano, prioridad y peso.

### Corregido
- **Manchas que parpadeaban encima de los objetos** con muchos objetos en escena: con carga el presupuesto adaptativo simplifica mas las mallas que ve la camara, y los reflejos y la GI por trazado de rayos salian de esa malla simplificada, por dentro de la completa, y chocaban con el propio objeto. Los rayos salen ahora por encima de lo que se puede desviar el LOD.
- Las sombras del sol cubren tambien lo que se desvia el LOD de la camara, y la malla de la sombra ya no se simplifica mas cuando el presupuesto baja el detalle (se sombreaba a si misma y cambiaba cada vez que el presupuesto cambiaba de nivel).

### Path tracing
- Boton **Path Tracing** en la barra de la vista Escena (como el Path Tracer de Unreal): una imagen de referencia con luz fisicamente correcta con los rayos por hardware. El primer punto sale del G-buffer (normal maps, terreno, voxeles) y los caminos rebotan por la escena real muestreando el material (difuso y especular GGX con VNDF), con luz directa del sol (con su disco: penumbra real) y de las luces locales con rayos de sombra, cielo, emision, niebla y ruleta rusa.
- Suma un camino por pixel y frame mientras nada cambie y se limpia solo; mover la camara, una luz, un objeto o cambiar un material empieza de nuevo. Clic derecho: rebotes, muestras maximas y empezar de nuevo. MCP: `graphics_settings` con `path_tracing`, `path_tracing_bounces` y `path_tracing_samples`.

### Efectos de camara
- **Motion blur** de la camara y de cada objeto con los vectores de movimiento: intensidad como el obturador (0.5 = 180 grados) y tope del rastro; el fondo quieto no se arrastra sobre lo que se mueve delante.
- **Profundidad de campo** con bokeh y la formula de una lente real: distancia de enfoque o autoenfoque, apertura (numero f) y focal en milimetros.
- **Distorsion de la lente** (barril o cojin) y **destellos del sol** (fantasmas, halo y estrella) que se apagan si algo tapa el sol.
- Todo en el Post-procesado global y en los volumenes, cada seccion con su *Sobrescribir*.

### Luces
- **Fuerza de la sombra** en cada luz (Strength de Unity, 0 a 1) para el sol, las puntuales y los focos; la respetan tambien la GI y los reflejos por trazado de rayos y el path tracing.

### Materiales de los modelos
- Clic derecho en un modelo del Proyecto (o en varios seleccionados) > **Crear materiales y asignarlos**, como *Extract Materials* de Unity: un `.crmat` por cada material del modelo en `Materials/<modelo>`, con sus factores y sus texturas.
- Las texturas que trae el modelo se sacan a `Textures/<modelo>`; el metal y la rugosidad empaquetados de glTF, la oclusion, la reflectancia y la cavidad quedan en mapas sueltos.
- Las que le faltan (un FBX con las rutas rotas, un pack con las texturas aparte) se buscan en el proyecto y junto al archivo original por el nombre del material, de la malla o del modelo con los sufijos habituales (`_BaseColor`, `_Albedo`, `_Normal`, `_Roughness`, `_Metallic`, `_AO`...); las de fuera se copian al proyecto.
- Cada material va a su hueco en cada pieza: las instancias de la escena abierta y todas las que se pongan despues ya salen con sus materiales. Los `.crmat` que ya existen no se sobrescriben.

## 0.7.4

### Sombras de focos y luces puntuales
- Se acabaron los **cuadros negros** y las manchas que salian en paredes, techos y modelos cerca de un foco o una luz puntual, y que desaparecian al acercarse. De lejos la camara dibuja los modelos simplificados (LOD) y el mapa de sombra de la luz tenia el modelo completo: donde la cara simplificada quedaba unos centimetros por detras, la superficie se sombreaba a si misma. El desplazamiento de la sombra cubre ahora lo que el LOD puede desviarse (como mucho un pixel de pantalla), sin despegar la sombra.
- Las sombras de las luces locales ya no **parpadean ni cambian de forma** al mover la camara: cada objeto proyecta con un detalle que solo depende de su distancia a la luz, y mas fino que antes (medio texel del mapa de esa luz; en focos de cono estrecho eran varios texeles y dejaban acne en la propia superficie).
- **Terreno**: se dibuja en el mapa de cada luz con sus propios trozos, recortados por el volumen de la luz (tambien lo que queda fuera de pantalla), y el mapa guardado se rehace cuando cambia el detalle del terreno cerca de la luz. Antes el terreno se sombreaba a si mismo a manchas al moverse la camara.
- Una **lampara que parpadea** (intensidad 0 a ratos) conserva su sombra durante el apagado en vez de soltar su hueco y obligar a redibujar las demas. El hueco se reconoce por la luz y no por su posicion en la lista: encender o apagar otra luz ya no reordena las sombras.

### Niebla
- El color de la niebla es la luz **media** del cielo mas el halo del sol, no el cielo de esa direccion: ya no "pinta" sobre las paredes el degradado, las nubes o la luna del skybox. De noche conserva un minimo con el color ambiente.

## 0.7.2

### Plantilla Tercera persona avanzada (Mixamo)
- Plantilla nueva con el personaje y las animaciones del **Locomotion Pack** de Mixamo. Usa el tuyo (gratis en mixamo.com; su licencia no deja repartirlo con el motor): el Hub lo encuentra en **Descargas** (el `.zip` o la carpeta) o donde le digas, y lo importa al crear el proyecto.
- Cada animacion pasa a un clip `.cranim` **en el sitio** y **medido** (lo que avanza por segundo, lo que gira, cuando despega y aterriza el salto): el script mueve al personaje a la misma velocidad y los pies no patinan.
- **Animator Controller** con un **Blend Tree 2D** (parado, andar, correr, de lado andando y corriendo, y de espaldas con el clip de andar al reves), el salto y cuatro giros en el sitio.
- Todo el juego en **Lua**: escalones y rampas sin saltar, pegado al suelo al bajar, salto sincronizado con la animacion, **apuntar** (clic derecho) con desplazamiento lateral y **giros de 90 y 180 grados en el sitio**, energia al correr, **IK de pies**, **mirada** y **mano** (E en una palanca: la agarra y la baja), camara con brazo de muelle que no atraviesa paredes, palancas, compuertas, cristales y depuracion (F1).

### Escala al importar (Scale Factor)
- Los FBX de Mixamo, Maya o 3ds Max van en **centimetros** y salian **100 veces mas grandes**. Ahora, como Unity: **Convert Units** usa la unidad que dice el propio archivo y **Scale Factor** multiplica el tamano.
- Clic en un modelo del Proyecto: el Inspector muestra sus **ajustes de importacion** (Scale Factor con botones x0.01 a x100, Convert Units, la escala final, el **alto en metros**, personaje animado, normal maps de DirectX, combinar mallas) con **Aplicar** (reimporta y rehace sus instancias) y **Revertir**.
- La escala va **dentro del modelo** (malla, huesos y animaciones), no en el Transform de la raiz: mide lo mismo lo pongas como lo pongas. Los modelos importados antes tienen Convert Units apagado: si alguno salia gigante, activalo y pulsa Aplicar.

### Animacion
- **IK suave**: la mirada ya no salta de golpe de un objeto a otro (el punto mirado se desplaza y el peso sube y baja poco a poco), y los pies, la cadera, las patas de los animales y los objetivos de manos y pies se amortiguan al cambiar de altura o de objetivo.
- Un clip de un Blend Tree con **velocidad negativa** suena al reves (andar de espaldas con el clip de andar).
- Un modelo sin animaciones propias (un personaje de Mixamo "sin animacion") se anima con un Animator Controller de clips `.cranim`.

### Editor
- En Play, el juego solo recibe teclado y raton con la vista **Juego** enfocada (como Unity): en la pestana Escena, WASD y el raton son solo de la camara del editor (antes movian las dos cosas a la vez). Al pasar a la Escena se suelta el raton capturado.

### Render Textures
- Cambiar el tamano de una Render Texture ya no cierra el editor aunque se este viendo su vista previa o la del material.
- La camara no ve las superficies que muestran su propia textura (una pantalla delante de su camara salia dentro de si misma una y otra vez).
- MCP: `inspect_asset` abre en el Inspector un material, una Render Texture o los ajustes de importacion de un modelo.

### Manual
- Plantilla *Tercera persona avanzada* en *Plantillas*; *Escala al importar (Scale Factor)* en *Proyecto e importacion*.

## 0.7.1

### Render Textures
- **Render Texture** nueva (`.crrt`, *+ Añadir > Render Texture*), como en Unity: una **Camera con Target Texture** dibuja lo que ve en esa textura en vez de en la pantalla, y cualquier **material** la usa en el hueco de **Color** o de **Emision**. Pantallas, camaras de seguridad, espejos, retrovisores, minimapas o retratos. Funciona en el editor (tambien fuera de Play) y en el juego exportado, con el mismo post-procesado que la pantalla.
- Inspector de la Render Texture con su tamano (botones 128 a 2048 y 16:9) y lo que tiene en ese momento; si cambia el tamano, se rehace sola.
- Desde Lua, `entity:setField("Camera", "target_texture", uuid)`: `getField`/`setField` ahora leen y cambian referencias a assets (materiales, Target Texture...) por su UUID.

### Vistas del editor
- **Free Aspect**: la vista Escena ocupa todo el panel y se dibuja a su tamano exacto (antes tenia la proporcion de la ventana, con bandas). Menu de **proporcion** en la Escena y en el Juego como el de Unity: Free Aspect, 16:9, 16:10, 21:9, 32:9, 4:3, 5:4, 3:2, 1:1, vertical 9:16 y 9:19,5, resoluciones fijas (720p, 1080p, 1440p, 4K, 1080x1920 movil) y una **resolucion propia**. Se recuerda por proyecto.
- **Modo de dibujo** de la vista Escena: **Lit**, **Unlit** (solo el color de los materiales), **Wireframe** (las lineas de mallas, terreno, voxeles y vegetacion) y **Lit + Wireframe**.

### Manual
- Pagina nueva **Render Textures**; modos de dibujo y proporcion de la vista en *Vista Escena y gizmos*; la proporcion de la vista Juego en *Play*; Render Textures en los huecos de textura de *Materiales*. 66 paginas y 784 entradas en el buscador.

### Corregido
- Aviso de Vulkan (imagen en layout `UNDEFINED`) en el primer frame tras abrir un proyecto o cambiar el tamano de la vista.

## 0.7.0

### Multijugador
- **Red** nueva (UDP con ENet) y API **`Network`** en Lua: `Network.host(puerto)` crea la partida (el servidor tambien juega) y `Network.connect(ip)` se une. Todo pasa por el servidor, que reenvia a los demas y puede comprobar lo que llega.
- **Mensajes** con cualquier valor de Lua (numeros, textos, `Vec3`, tablas): `Network.send("chat", datos[, destino])` y `Network.on("chat", function(datos, de) end)`, fiables y en orden. Avisos al entrar y salir jugadores (`onPlayerJoined`, `onPlayerLeft`, `onConnected`, `onDisconnected`), ping y estadisticas.
- **Objetos de red**: `Network.spawn(prefab, posicion, dueno)` crea un prefab en todos; su dueno lo mueve (`entity:isMine()`) y los demas lo ven suavizado, con su Rigidbody cinematico. **Variables sincronizadas** (`setNetVar` / `getNetVar`). Quien entra tarde recibe todo como esta; si alguien se va, sus objetos desaparecen. `Network.loadScene` cambia la escena de todos. Componente **Objeto de red** para ajustar frecuencia y suavizado, y **Fisica local en los demas**: los objetos con fisica del servidor (balones, cajas) se simulan tambien en cada cliente y se corrigen con lo que llega, asi cualquier jugador los empuja al pasar y no solo el que crea la partida.
- La barra de la Escena muestra la red durante el Play (servidor o cliente y jugadores). Salir de Play o cerrar el juego cierra la partida.

### HTTPS: servidores y webs
- API **`Http`** en Lua para mandar y recibir datos de servidores y webs de forma segura: `Http.get(url, funcion)`, `Http.post(url, datos, funcion)` (una tabla se manda como JSON) y `Http.request{...}` para cualquier metodo, con cabeceras propias (tokens). La respuesta llega a la funcion con `ok`, `status`, `body`, `headers`, `error` y **`data`** (el JSON ya decodificado). Van en segundo plano: el juego no se para.
- **Seguridad**: solo `https://` con TLS 1.2/1.3 y el certificado comprobado por Windows (caducado, de otro dominio o autofirmado = rechazado); `http://` solo a `localhost` para pruebas; nunca redirige de https a http; cabeceras sin saltos de linea; tiempo maximo (20 s) y tamano maximo de la respuesta (32 MB). Al salir de Play se cancela lo pendiente.
- **`Json`**: `Json.encode(tabla)` y `Json.decode(texto)`. Tambien `Http.urlEncode`, `Http.query`, `Http.pending` y `Http.cancelAll`.

### Plantilla Online (todo en Lua)
- Nueva plantilla en el Hub: menu para **crear partida o unirse por IP**, **jugadores sincronizados** con su color, **chat** con nombres, **marcador** con puntos y ping, **monedas, un balon y cajas** con fisica del servidor (F patea), **porterias y goles**, rondas y **eventos** (lluvia de monedas, monedas dobles). El servidor decide los puntos. Scripts `Red.lua`, `JugadorRed.lua` y `MonedaRed.lua`.

### Mundo abierto y vegetacion
- Componente **Vegetacion** (*GameObject > Vegetacion (bosque)*): **millones de arboles** (pinos, robles y abedules) sembrados en segundo plano sobre el terreno, sin agua, pendientes fuertes ni **claros**. Se dibujan en la GPU: un compute shader los recorta y elige entre **3 niveles de detalle**, con sombras cercanas y viento.
- Plantilla **Mundo abierto (rendimiento)**: una **isla de 8 x 8 km** con relieve, playas y nieve, **oceano** alrededor y unos **2 millones de arboles**, con un personaje en tercera persona y un **panel de rendimiento** (FPS, ms de CPU y GPU, arboles y triangulos). Teclas para cambiar calidad, densidad, distancia, sombras y viento. En una RTX 4060 Ti: unos 400.000 arboles dibujados a mas de 100 FPS.
- **Niebla ajustable** en el post-procesado (densidad y caida con la altura), tambien en el agua. La de siempre era demasiado espesa para mundos de kilometros.
- `Graphics.get` da las cifras de la vegetacion (`foliage_trees`, `foliage_visible`, `foliage_triangles`).

### Animacion: Blend Trees
- Un estado del Animator puede ser un **Blend Tree 1D** (andar, trotar y correr segun `Velocidad`) o **2D** (moverse en 8 direcciones con dos parametros), con los pasos de los clips sincronizados. Grafico en el Inspector con el valor actual y el peso de cada clip; *Plantilla 8 direcciones*.
- **Fundido** en las transiciones: la pose pasa del estado viejo al nuevo en los segundos que elijas (antes el cambio era seco).

### Actualizaciones
- **SHA-256**: el paquete se publica con su `Cramion-win64.zip.sha256` y el actualizador no instala una descarga que no coincida.
- **Canal beta**: opcion *Estable / Beta* en el Hub y en el actualizador para recibir tambien las versiones previas (`0.7.0-beta.1`), marcadas como *Beta*.

### Lua
- **Autocompletado** completo en el editor de scripts: `Network`, `Http`, `Json`, la respuesta de Http (`res.`) y los contactos de choque (`contact.`), los metodos de red de las entidades, `OnNetVar`, las claves nuevas de `Graphics` y lo que faltaba de la 0.6.1: huesos, IK, ragdoll, sockets, `getField`/`setField`, las propiedades de interfaz (`text`, `value`, `color`, `interactable`) y los metodos de las mallas por codigo (`mesh:apply()`, `mesh.vertices`...).

### Manual
- Paginas nuevas **Network (multijugador)** y **Http y Json**; plantillas Online y Mundo abierto; Vegetacion en *Herramientas de mundo*; Blend Trees y fundido en el Animator; niebla en *Render*; SHA-256 y canal beta en *Actualizaciones*. 65 paginas y 774 entradas en el buscador. `OnNetVar` y `OnOriginShift` en *Ciclo de vida*; seccion Red en *Entity*.

## 0.6.2

### Actualizaciones
- **Actualizador** nuevo, `CramionUpdater.exe`: aplicacion aparte con su propia interfaz (Direct3D 11, funciona aunque Vulkan falle). Busca la ultima version en GitHub, ensena las novedades, descarga `Cramion-win64.zip` con progreso y velocidad, lo descomprime comprobando cada archivo (CRC) e instala sobre la carpeta del motor. Si algo falla **todo vuelve a como estaba**. Tambien **Reinstalar** (reparar) y **Omitir esta version**.
- **Se guarda todo antes de actualizar**: el editor guarda la escena (una escena nueva va a `Assets/Scenes`), los prefabs abiertos, los scripts, el material y el Animator, se cierra, y al terminar se **vuelve a abrir el mismo proyecto**. Si el actualizador se abre por su cuenta, pide lo mismo a cada editor abierto.
- El editor **avisa** cuando hay version nueva (abajo a la derecha, y *Ayuda > Buscar actualizaciones*). Se puede desactivar la busqueda al abrir.
- **Reinstalar** desde el Hub (*Actualizaciones*), desde *Ayuda > Buscar actualizaciones* o desde el actualizador: descarga otra vez la version publicada y repara los archivos que falten o esten danados, guardando todo antes igual que al actualizar.

### Hub
- Rediseno: barra lateral con iconos y secciones, tarjeta de la version (al dia / version nueva), **Actualizaciones** (instalada y publicada, novedades, actualizar, opciones) y **Aprender** (manual, Lua, shaders, Discord, GitHub). Proyectos en **tarjetas o lista** y ordenados por fecha o nombre.

### Corregido
- **Sin consola**: `CramionEditor.exe` y `cramion.exe` abrian una ventana de consola negra detras. Ahora son aplicaciones de ventana, como el player (los mensajes siguen en el panel *Consola* del editor).
- **Camara de la Escena**: al volar con el boton derecho, el raton chocaba con el borde de la vista o de la pantalla y la camara dejaba de girar hasta soltar y volver al centro. Ahora el cursor se oculta y se queda fijo mientras se vuela (el giro llega en bruto, sin tope) y al soltar vuelve donde estaba.
- **Polvo (luz volumetrica)**: con el presupuesto adaptativo activado, el polvo se apagaba cuando el frame iba justo y solo volvia al mirar al cielo o al sol (el frame se abarataba). Ahora el presupuesto solo lo abarata (la mitad de tramos por rayo y sin rayos en pantalla); nunca lo quita.
- **IK de animales**: la inclinacion del cuerpo con la pendiente iba al reves (al bajar un escalon levantaba el morro y se torcia) y ahora gira alrededor del centro entre caderas y hombros. **Mirar** con el cuello ya no puede pasar del angulo maximo: el giro total se calcula una vez y se reparte entre los huesos (antes, con el objetivo detras, el cuello se retorcia).
- Ejecutar Lua fuera de Play (consola del editor o `run_lua` del MCP) con `Scene.find` cerraba el editor.
- **Ajustes de render**: el interruptor de sombras y el desplegable de su resolucion se llamaban los dos "Sombras" (ImGui avisaba de un ID repetido). Ahora son *Activar sombras* y *Sombras* (resolucion).

### Manual
- Pagina nueva **Actualizaciones** (avisos, guardar todo antes, instalar, reinstalar y opciones); el Hub nuevo en *Interfaz y pestanas*; el polvo con el presupuesto adaptativo en *Render*. 63 paginas y 697 entradas en el buscador.

## 0.6.1

### Esqueletos: IK de animales, ragdoll y phys bones
- **Ragdoll** (componente nuevo, *Fisica*) con Jolt: una capsula por hueso unidas por articulaciones *swing-twist* con limites de doblar y girar, masa repartida y friccion en las articulaciones. Apagado sigue a la animacion; al activarlo (`entity.ragdoll = true`) **cae con la velocidad que llevaba la animacion**, su propio collider sale de la simulacion y la entidad va con el cuerpo; al apagarlo **vuelve a la animacion mezclando**. Los huesos se eligen solos para **humanos y animales** (cuerpo, columna, cuello, cabeza, patas y cola) o se generan en el Inspector para ajustarlos. Empujones con `entity:addRagdollForce(impulso, hueso)`. En la Escena se ven sus capsulas.
- **Phys Bones** (componente nuevo) como los de VRChat: pelo, coletas, colas, orejas, faldas y capas con **pull, spring, stiffness, gravedad y gravity falloff, immobile, angulo maximo, radio (y en la punta) y punta extra**, sin estirarse. **Phys Bone Collider**: esfera, capsula o plano (tambien "dentro"). *Detectar pelo, colas, orejas...* crea las cadenas por el nombre de los huesos.
- **IK para animales**: cadenas de **1 a 16 huesos** (FABRIK con *pole*): patas de 3 huesos de perros y caballos, cuellos, colas, tentaculos. **Patas al suelo** en cualquier esqueleto (escaleras, piedras, pendientes): el cuerpo baja lo que baje la pata mas baja y, con 3 o mas patas, **se inclina con la pendiente**. **Mirar** con cualquier hueso repartiendo el giro por el cuello. Objetivos como entidad o como **punto del mundo**. *Configurar automaticamente* reconoce patas (delante/detras, izquierda/derecha), cabeza, cuello y cola por la forma del esqueleto; *Crear objetivos* pone uno en cada cadena.
- **Esqueleto (huesos)** (componente nuevo): dibuja los huesos en la Escena (clic en una articulacion para resaltarla, nombres), los lista en el Inspector en arbol con buscador y permite **girar, desplazar y escalar** cualquier hueso encima de la animacion.
- **Bone Socket** (componente nuevo): una entidad **sigue a un hueso** (espada en la mano, sombrero, collider en la cabeza) o **mueve el hueso** (posar con el gizmo). *Socket aqui* en el Esqueleto lo crea.
- Los componentes de esqueleto pueden ir en la **raiz del modelo**: las piezas de un personaje (cuerpo, ropa, pelo) comparten la pose, el IK y el ragdoll. Lo enganchado a un socket no los hereda.

### Lua
- **Graphics**: toda la configuracion grafica desde un script (como `QualitySettings` + `Screen` de Unity): `Graphics.setQuality("Alta")`, escalado (`upscaler`, `resolution`, `resolution_scale`), nitidez, VSync, presupuesto adaptativo y FPS objetivo, **calidad de sombras y de texturas**, trazado de rayos, sonda de reflexion, occlusion culling, **ventana** (maximizada, pantalla completa, ventana con tamano) y resoluciones del monitor. `Graphics.options()` para montar un menu y `Graphics.save()` guarda lo que elige el jugador en el juego exportado. **`Graphics.post`** cambia el post-procesado de la escena (`Graphics.post.bloom = false`). En el editor, lo que cambien los scripts se deshace al parar el Play.
- **Cualquier campo de cualquier componente**: `entity:getField("Light", "intensity")`, `entity:setField("PhysBones", "chains[1].pull", 0.5)` (listas desde 1; `[n+1]` anade) y `entity:getFields("Ragdoll")`.
- Huesos: `getBones`, `getBonePosition`, `getBoneRotation`, `setBoneRotation`, `setBoneOffset`, `setBoneScale`, `resetBone(s)`, `showBones`. IK: `setIKTarget` (entidad, punto o nil), `setIKHint`, `setIKWeight`, `setLookAt`, `setFootGrounding`, `setupCreatureIK`. Ragdoll: `entity.ragdoll`, `addRagdollForce`, `setupRagdoll`. `setupPhysBones`. Sockets: `attachToBone`, `detachFromBone`.

### Plantilla Criaturas
- Nueva plantilla en el Hub: un **perro** que recorre escaleras, una rampa y piedras apoyando cada pata con IK, con la cola y las orejas fisicas, un sombrero enganchado a la cabeza y la cabeza siguiendo a una pelota; y un **maniqui** que apoya un pie en un escalon, mueve su coleta y cae como un ragdoll. R, F, B, I y P para probarlo todo. Los dos modelos (esqueleto, malla skinneada y animaciones) se generan por codigo.

### Manual
- Pagina nueva **Esqueletos: IK, ragdoll y phys bones** y pagina **Graphics**; referencia de los componentes nuevos; plantilla Criaturas. 62 paginas y 686 entradas en el buscador.

## 0.6.0

### Espacios de trabajo (pestañas)
- **Pestañas debajo del menú**, como los editores de assets de Unreal: **Escena** (todo el editor, como siempre) y una pestaña por cada **prefab** o **script** abierto. Clic para cambiar; la ✕ cierra.
- **Editar un prefab en su pestaña**: doble clic en el `.crprefab` del Proyecto, *Abrir (editar)* en su menú, el botón **Abrir** de la barra azul del Inspector o *Prefab → Abrir prefab* en la Jerarquía.
  - Escenario propio con el prefab solo: **Jerarquía a la izquierda, vista en el centro, componentes (Inspector) a la derecha**, Proyecto y Consola abajo. Con el cielo de la escena y una luz (que no salen en la Jerarquía).
  - Todo lo que se crea o se suelta va dentro de la raíz del prefab. Deshacer/rehacer propio de la pestaña.
  - **Guardar** (Ctrl+S o el botón de la banda azul) escribe el `.crprefab` y **todas sus instancias de la escena se actualizan** al volver, respetando sus cambios propios.
  - Cerrar con cambios pregunta *Guardar / Descartar / Cancelar*. Al salir del editor se guardan solos.
  - Play, abrir o crear escena y Exportar vuelven antes a la pestaña Escena.
- **Scripts en su pestaña**, a toda la ventana, con el **árbol de carpetas y assets a la derecha** (buscar, clic en un `.lua`/`.crshader` lo abre, doble clic en un prefab o escena lo abre, menú: nuevo script, copiar ruta, mostrar en el Proyecto).

### Plantilla MMO RPG (todo el juego en Lua)
- Nueva plantilla en el Hub: **MMO RPG**. El motor solo pone el mundo y la interfaz; **todos los sistemas son scripts de Lua** (`Heroe.lua`, `Enemigo.lua`, `Bot.lua`, `NPC.lua`) que se pueden leer y cambiar.
  - Mundo: pueblo (Villa Alba) con casas, plaza, mercado y capilla; Bosque Gris con lobos; campamento goblin con empalizada y chamanes; guarida del **Rey Goblin** (jefe con pisotón en área que avisa antes).
  - Combate: objetivo con **Tab** o clic mirando al enemigo, **Golpe**, **Bola de fuego** (con barra de lanzamiento que se interrumpe al moverse), **Curar** (nivel 2), **Torbellino** en área (nivel 3), pociones, maná, enfriamientos y enfriamiento global, críticos, ataque automático, números flotantes.
  - Progresión: experiencia y 10 niveles, estadísticas, **equipo** (arma y armadura), **inventario** de 20 huecos, **tienda** (comprar y vender), **5 misiones** (matar y recoger) con diálogos y marcas `!` sobre los personajes.
  - Enemigos con IA: patrulla, aggro, *leash* (vuelven a casa curándose), bolsas de **botín** y reaparición.
  - **Otros jugadores simulados** que cazan, mueren, reaparecen y hablan por el chat.
  - Interfaz: marcos de jugador y objetivo, barra de habilidades con enfriamientos, experiencia, chat, seguimiento de misiones, **minimapa**, inventario, personaje, diario, diálogos, muerte y ayuda (H).
  - La partida se guarda sola (Prefs); F9 la borra.

### Manual
- Manual completado: nuevo grupo **El editor** (interfaz y pestañas, vista Escena y gizmos, Jerarquía e Inspector, Proyecto e importación, Play y deshacer, herramientas de mundo, ventanas de herramientas, materiales, render y rendimiento, exportar y compilación, plantillas y atajos de teclado).
- Nuevo grupo **Componentes**: la referencia de los 46 componentes con **todas sus propiedades** (nombre, clave, tipo, valor por defecto, rango u opciones y ayuda), generada desde el propio motor con `cramion_docgen` para que no se quede atrás.
- 60 páginas y 616 entradas en el buscador.

### Corregido
- **Sombras de contacto** rehechas: recorren la profundidad **píxel a píxel** en pantalla (como las *screen space shadows* de Days Gone) y su rayo solo cubre lo que la cascada no resuelve (unos 10 texels de su mapa; *Largo máximo* es solo un tope). Antes el rayo de 0,5 m sacaba de la pantalla la sombra entera del personaje: se veía en **escalones**, duplicaba la de la cascada y **se deformaba al mover la cámara**. Sin TAA ya no usan ruido; con TAA la penumbra se suaviza con un ruido distinto cada frame. Se acabaron también los puntitos negros, el *acné* en troncos y cilindros y el negro de lejos.
- **Luz volumétrica (polvo)**: ahora también la ilumina el **cielo** desde todas direcciones (como el *Sky Light* de la niebla volumétrica de Unreal). Antes solo se veía mirando hacia el sol: de espaldas el polvo solo oscurecía.
- **Revisión de todos los shaders** (8.200 líneas):
  - Recorte alfa (`surface`, `skinned`, `voxel`): el `discard` iba antes de calcular derivadas (antialiasing especular, decals, mips); en los bordes de hojas y rejas salían valores indefinidos. Ahora se descarta al final.
  - Terreno: las capas se leían con mip automático dentro de una rama; en la mezcla entre capas salían brillos y costuras. Ahora con `textureGrad`.
  - Modelos con parallax: las texturas eligen el mip con la UV original (menos aliasing en los escalones del relieve).
  - Normales con **escala no uniforme** (cajas estiradas, esferas achatadas): se transformaban con la matriz del modelo tal cual y la luz caía mal; ahora con su inversa traspuesta (como ya hacía el trazado de rayos).
  - TAA: evitados píxeles blancos de un frame (*fireflies*) al deshacer la compresión de la historia.
  - Reflejos del agua: el ruido del trazado cambia cada frame (antes un patrón quieto). SSR: coordenada sin inicializar al salir de pantalla.

### Audio: efectos, oclusión y reverberación
- **Oclusión** en el **Audio Listener** (activar/desactivar con su casilla, `Audio.setOcclusion(on)` o `camara.audioOcclusion = false`): un sonido 3D con colliders en medio (paredes, una puerta cerrada, el techo de una casa) se oye **tapado**, más bajo y sin agudos, con fundido al abrir o cerrar. Ajustes: agudos tras una pared, volumen por pared, paredes como mucho, rapidez. No cuentan triggers, el propio sonido ni el cuerpo del jugador.
- **Efectos por Audio Source**: paso bajo, paso alto, eco (retardo, repetición, mezcla) y envío a reverberación; `entidad:setSoundEffect("lowpass", true, 800)`.
- **Audio Reverb Zone** (componente nuevo): esfera con tipo Habitación, Baño, Sala grande, Cueva, Estadio, Bosque, Bajo el agua o personalizado.
- **Paso bajo general** en el Audio Listener (bajo el agua, pausa): `Audio.setLowPass(true, 600)`.
- En Play, el Inspector del sonido dice cuántas paredes lo tapan y la Escena dibuja la línea al oyente (roja si está tapado), además del alcance y las zonas.

### Configuraciones de compilación
- *Archivo → Configuraciones de compilación…*: perfiles de exportación como los Build Profiles de Unity (`ProjectSettings/BuildConfigs.json`, viajan con el proyecto). Nueva, Duplicar, Borrar; doble clic o *Usar esta configuración* la hace activa.
  - **Nombre del juego**: el `.exe`, la carpeta exportada, el título de la ventana y la pantalla de carga.
  - **Versión** (opcional en el título de la ventana).
  - **Icono de la app**: suelta una imagen del Proyecto (PNG, JPG, TGA, BMP) o elige un `.ico`. Se escribe **dentro del .exe** (16 a 256 px): Explorador, barra de tareas y ventana.
  - **Escena inicial**, **ventana** (maximizada, pantalla completa sin bordes o ventana con tamaño), **static batching** y **Mostrar FPS** de desarrollo.
- La ventana *Exportar juego* elige la configuración y muestra el `.exe` que va a salir.

### Pintar prefabs
- **Herramienta de pintado de prefabs** (botón **B Pintar** en la vista Escena, tecla **B**, o *Ventana → Pintar prefabs*), como el Foliage de Unreal pero con prefabs de verdad: árboles con su script, rocas con su collider, cofres…
  - **Grupos de pintado** (`.crpaint` en `Assets/PaintGroups`): arrastra prefabs del Proyecto a la ventana. Cada uno con su **peso** (cuántos salen frente a los demás), **escala aleatoria**, **alinear al suelo** (0 = vertical como un árbol, 1 = sigue la pendiente como una roca), **giro aleatorio** y **hundir** en el suelo.
  - Se pinta **todo el grupo** o **solo el prefab elegido**.
  - **Pincel**: radio (Ctrl + rueda o `[` `]`), **densidad** por 100 m² (repasar no amontona: rellena hasta esa densidad), **separación mínima** entre objetos y **pendiente máxima**. **Mayús + arrastrar borra.**
  - Apoya en los colliders (también Mesh Collider) y en los terrenos; lo ya pintado no cuenta como suelo.
  - Cada trazo es un paso de deshacer. Lo pintado queda bajo *Pintado - &lt;grupo&gt;* en la Jerarquía, como instancias normales de su prefab. *Seleccionarlos* y *Borrar todos* en la ventana.
- MCP: herramienta `paint_prefabs`.

### Volúmenes de post-procesado
- El componente **Post-procesado** es ahora un **Volume como el de Unity**: forma **Global**, **Caja** o **Esfera** (con la posición, el giro y la escala de la entidad).
  - Con la cámara dentro de una caja o esfera se usa ese volumen; fuera, el global. La **distancia de mezcla** hace la transición suave al acercarse; **peso** y **prioridad** deciden cómo se combinan varios.
  - Un volumen local **solo cambia las secciones que marca como Sobrescribir** (exposición, bloom, color, viñeta, lente, efectos…); el resto sale del global.
  - *GameObject → Volumen de post-procesado → Global / Caja / Esfera*. Uno nuevo empieza con el aspecto del global actual.
  - En la Escena se ven la forma y, más tenue, la zona de transición.
- Las escenas antiguas siguen igual: su post-procesado es global.

### Agua
- **Olas interactivas** (como en Red Dead Redemption): **todo lo que tiene collider** (Box, Sphere, Capsule, Mesh, Wheel), Rigidbody o es un agente de navegación y cruza la superficie empuja el agua, se mueva por física, por script, por animación o con el gizmo del editor. Lo que está **quieto** y atraviesa el agua (postes, rocas, pilares; hasta 10 m) es un **obstáculo: las ondas chocan y rebotan**. Al caer, **salpicadura con espuma** según la velocidad; al moverse, **estela**. Las ondas se propagan, se cruzan, rebotan y se apagan solas. Simulación de la ecuación de onda en 48 × 48 m alrededor de la cámara (celdas de 25 cm, 60 Hz), en el océano, los lagos y los ríos.
- **Ríos**: la corriente sigue el camino de los puntos. Antes el rizado y la espuma se movían en el mundo con la dirección de cada sitio y se deformaban cada vez más (y más cuantos más puntos). La curva es ahora un Catmull-Rom centrípeto: sin bucles ni panzas con puntos a distancias desiguales.
- **Cáusticas bajo el agua**: con la cámara dentro del agua, el fondo y los objetos sumergidos reciben las cáusticas del sol (con su sombra). Antes solo se veían desde fuera.

### Animación
- **Cinemática inversa (IK)**: componente **IK** (*Animación*) sobre la pose animada de cualquier modelo con esqueleto.
  - **Manos y pies** a una entidad objetivo (IK de dos huesos analítico, exacto), con **codo/rodilla hacia** otra entidad (pole), peso y *copiar giro*.
  - **Mirar**: la cabeza (y un poco el cuello) sigue a una entidad, con ángulo máximo.
  - **Pies en el suelo**: cada pie se apoya en lo que tiene debajo (escaleras, pendientes, rocas), la cadera baja para que la pierna llegue y el pie se inclina con el suelo. No cuenta el propio personaje.
  - **Cadenas** de dos huesos por nombre para esqueletos no humanos (colas, brazos robóticos).
  - Los objetivos son entidades normales: se mueven a mano, por script o con física.
- **Animación procedural**: componente **Animación procedural** (*Animación*), encima de la animación o sin ella.
  - **Huesos con muelle** (pelo, colas, capas, antenas, pendientes): cada cadena se mueve con inercia, gravedad, rigidez y amortiguación, sin estirarse, y **choca con el cuerpo** (cabeza, pecho, cadera). Al mover el personaje se quedan atrás y rebotan.
  - **Patas procedurales** (arañas, cangrejos, robots, dragones): cada pie se queda clavado en el suelo y **da un paso en arco** cuando el cuerpo se aleja; los grupos se turnan (diagonales, trípode), el pie se adelanta según la velocidad y el cuerpo sube, baja y se inclina con el suelo que pisan.
  - **Capas**: **respirar** (el pecho sube y baja), **inclinarse** al acelerar, frenar o girar, y **ruido** suave en huesos sueltos (antenas, colas en reposo).
  - Orden por frame: animación → capas y patas → IK → huesos con muelle.
- **Humanoides y retargeting** (como el Avatar de Unity): los esqueletos humanos se reconocen solos por los nombres de sus huesos (Mixamo, Unreal, Blender/Rigify, 3ds Max Biped y nombres sueltos). Un clip `.cranim` de un humanoide **se usa en otro humanoide** aunque sus huesos se llamen distinto, tengan otros ejes, otras proporciones, otra escala (cm/m), otro "arriba" (Z o Y) o esté en pose A en vez de T: se convierte al cargarlo, hueso a hueso en el espacio del personaje, y la cadera se desplaza escalada por la altura. Los `.cranim` guardan ahora su esqueleto (vuelve a extraer los antiguos para convertirlos).
- **Navegador**: los modelos y clips humanoides llevan una **insignia** (círculo con el icono de SkinnedMesh) abajo a la derecha de su miniatura.

### Editor
- **Abrir un proyecto no congela la ventana**: el Hub se cierra y sale un diálogo con el logo del motor y una **barra de progreso** (como Unity): abrir el proyecto, leer la escena, cargar los modelos **en otro hilo** (con el nombre de cada uno), subirlos a la GPU y preparar la física.
- **Add Component rediseñado**: ventana grande centrada en la pantalla, buscador con el **filtro de categorías en un desplegable** a su derecha y los componentes en una **rejilla de fichas** con icono, nombre y el color de su categoría (como Unreal). Enter añade el primero.

## 0.5.1

### Gizmos
- **El gizmo de mover, rotar y escalar se dibuja siempre encima y opaco**, como en Unreal. Antes se probaba contra la profundidad de la escena y, dentro del objeto seleccionado (casi siempre), se veía al 22 % y desteñido.
- **Más grueso y más grande**: líneas de 5 px, flechas y cubos más gordos, un 30 % más grande en pantalla. Color plano, sin iluminación.
- **Rotar**: sin el círculo blanco de la vista, que estorbaba. Nueva **bola central de giro libre**: al arrastrarla el objeto gira alrededor de su centro siguiendo el ratón (horizontal = eje arriba de la vista, vertical = eje derecho), como en Blender o Maya. Un paso de deshacer por arrastre.
- **Mesh Collider completo**: antes solo se dibujaban sus primeros 12.000 triángulos y faltaba un trozo. Ahora, si hay demasiados, se reparten por toda la malla. Los triángulos se guardan por objeto en vez de pedirlos a Jolt en cada frame.

### Materiales
- **Nuevos mapas en el `.crmat`**, los de los packs de escaneos (Megascans, Poly Haven…):
  - **Altura / Displacement** con *parallax occlusion mapping*: piedras y grietas con profundidad real al mirarlas de lado. *Relieve → Profundidad (m)*, en metros (0,03 = 3 cm), igual para un suelo que se repite que para un escaneo con toda la malla en una sola UV. Desplazamiento limitado en ángulos rasantes (sin estirones) y se apaga solo a más de 30 m.
  - **Cavidad**: las grietas pierden reflejo y luz ambiental (con *Fuerza cavidad*).
  - **Specular**: reflectancia por píxel (0,5 = la del material), como el Specular de Unreal.
  - **Gloss**: brillo = 1 − rugosidad, si no hay mapa de rugosidad.
  - **Bump**: relieve fino convertido en normal map, si no hay normal map.
- **Crear material desde una imagen** encuentra solas sus compañeras por el sufijo: `_Normal`, `_Roughness`, `_AO`, `_Displacement`, `_Cavity`, `_Specular`, `_Gloss`, `_Bump`… Un pack de Megascans queda completo arrastrando su BaseColor.
- Los mapas nuevos se empaquetan en las texturas que ya existían (sin más memoria de descriptores ni pasadas).

### MCP
- Nueva herramienta `set_gizmo` (mover, rotar, escalar o ninguno; ejes locales o del mundo).
- `create_material` acepta `from_image` (busca las compañeras de un pack) y los mapas nuevos: `height_texture` y `height_scale`, `roughness_texture`, `occlusion_texture`, `cavity_texture`, `specular_texture` y `gloss_texture`.

## 0.5.0

### Rendimiento
- **Presupuesto adaptativo** (nuevo sistema del motor, activado por defecto). Objetivo: que el juego llegue a los FPS pedidos en cualquier PC, también de gama baja.
  - **Perfil de hardware** al arrancar (VRAM y GPU integrada o dedicada): Bajo, Medio, Alto o Ultra. De él dependen la resolución del mapa de sombras y desde dónde empieza el gobernador.
  - **Mapa de sombras según el hardware**: 1536 / 2048 / 4096 / 6144 por cascada. Antes siempre era 6144, **576 MB de VRAM**; en un PC de gama baja ahora ocupa 36 MB. Se puede fijar a mano en *Gráficos → Sombras*.
  - **Gobernador de frame con costes aprendidos**: cada frame lee el tiempo de GPU de cada pasada. Si no llega al objetivo, baja un paso la palanca que más milisegundos ahorra por cada punto de calidad perdido. Las palancas son: detalle de mallas, detalle de sombras, luz volumétrica, sombras de contacto, SSAO, reflejos, GI y resolución interna con FSR 1. Tras cada cambio mide lo que ahorró de verdad en ese PC y en esa escena, y lo recuerda. Con eso sube la calidad cuando sobra tiempo, sin pasarse y sin oscilar. Nunca activa algo que el usuario apagó.
  - **Sombras por texel**: cada cascada elige el LOD que su resolución puede mostrar y no dibuja los objetos más pequeños que su texel. Ya no depende de la cámara, así que las cascadas guardadas dejan de rehacerse al moverse. Con el detalle de sombras bajado, las cascadas lejanas se actualizan con menos frecuencia.
  - **Objetos de menos de un píxel**: la cámara no los dibuja, pero su sombra sigue. Los LODs se eligen con la resolución interna: si baja la resolución, las mallas también pueden ser más simples.
  - *Gráficos → Presupuesto adaptativo*: activarlo, FPS objetivo (30 a 240) y estado en vivo de cada palanca. Se guarda en `Graphics.ini` y el juego exportado lo usa igual.
  - MCP: herramienta `graphics_settings`; `performance_stats` incluye el estado del presupuesto.
  - Prueba con una GPU simulada 3 veces más lenta: pasa de 21 a 60 FPS en 3,5 s y se queda estable.
- **LODs automáticos** (meshoptimizer). Al cargar cada modelo estático de más de 4096 triángulos se generan hasta 5 niveles simplificados, cada uno con la mitad de triángulos que el anterior. En follaje también se quitan las briznas y hojas que ya no se ven. En cada frame, cada objeto se dibuja con el nivel más simple cuyo error en pantalla no pasa de **1 píxel** (el criterio de Nanite): no hay distancias que ajustar. **Las sombras usan el mismo nivel.** Se ajustan en *Post-procesado → Rendimiento* (*LODs automáticos* y *Error máximo (px)*). El `.crdata` no cambia: los LODs viven solo en memoria. *Estadísticas* y la herramienta MCP `performance_stats` muestran los triángulos con LOD y cuántos objetos van simplificados. Ejemplo real: una mata de hierba de 185.850 triángulos baja a 5.807 a lo lejos, y un acantilado escaneado de 2 millones, a 62.000.
- **Static batching al exportar.** Nueva casilla **Static** en el Inspector (junto al nombre; pregunta si aplicarla a los hijos). Al exportar con *Combinar mallas estáticas*, las mallas Static de cada escena se hornean en un lote: materiales iguales por contenido (factores y bytes de las texturas) en una sola llamada, clusteres espaciales para que el culling en GPU siga descartando lo que no se ve, una pieza por modo de sombra, `.crmat` conservados. No se combinan las mallas repetidas y grandes (ya van instanciadas), ni lo que tiene Animator, Script o un Rigidbody no estático. El proyecto no cambia: solo la copia que va al juego.
- **Batching de sombras y del pase de cámara**: los tramos visibles seguidos del buffer de índices se dibujan en una llamada (sombras opacas: sin importar el material; recortadas y cámara: por material). Nuevo contador *llamadas de sombras* en Estadísticas.
- **Clusteres independientes de la escala**: rejilla relativa a la caja de cada malla y un mínimo de 1024 triángulos por cluster. Antes, un FBX en centímetros acababa en celdas de 5 cm (miles de submallas). Los `.crdata` antiguos se reagrupan al cargarlos; reimportar los guarda así.
- **Agua**: las ondas más finas que un píxel no calculan senos ni cosenos (solo cuentan como rugosidad).

### Iluminación
- **Caché de radiancia en el mundo** (como SHaRC de NVIDIA o la *surface cache* de Lumen). Es una tabla hash de celdas en el mundo, de 25 cm cerca de la cámara y más grandes lejos, con una entrada por cada orientación de la superficie. Guarda la luz que llega a cada superficie: el cielo que ve de verdad más la luz rebotada.
  - La llenan los píxeles de la GI y rayos secundarios desde los impactos, que cubren también lo que está fuera de pantalla.
  - Cuando un rayo de GI o de reflejo choca, lee esa celda. Antes suponía que cualquier punto veía la mitad del cielo.
  - **Rebotes infinitos**: cada frame encadena un rebote más sobre la luz guardada. Las esquinas y los interiores reciben la luz que les corresponde.
  - **Sin fugas de cielo** en cuevas y habitaciones.
  - **Más estable**: la media vive en el mundo, no en los píxeles.
  - Se vacía sola al desplazarse el origen flotante o al cambiar de escena. Solo con trazado de rayos.
- **Sombras de contacto** del sol en pantalla (12 pasos, a menos de 60 m, solo donde la cascada no ha oscurecido ya). *Post-procesado → Efectos → Sombras de contacto* y su largo.
- **Compensación de energía por dispersión múltiple** (Kulla-Conty / Fdez-Agüera) en la luz directa y en el IBL.
- **Sol con tamaño angular** (0,53°) en el especular: sin puntos blancos que parpadean en superficies pulidas.
- **Oclusión del horizonte** en los reflejos con normal maps.

### Agua
- **Oleaje JONSWAP**: 24 ondas de Gerstner muestreadas del espectro del mar real (direcciones repartidas alrededor del viento, fases pseudoaleatorias). *Altura de ola* = altura significativa. Misma tabla en el shader y en la flotación.
- Olas, texturas del terreno y nubes **relativas a su propio origen**: no saltan con el origen flotante.
- **Reflejo del cielo real** (con las nubes volumétricas) cuando esa parte del cielo está en pantalla; sin la franja marrón en el horizonte.
- **Dispersión subsuperficial** (modelo de Atlas, GDC 2019) en las crestas a contraluz.
- **Espuma** de vetas y burbujas de ruido deformado (sin celdas poligonales) y solo donde rompen las olas grandes.
- Brillo del sol con GGX completo (Smith, Fresnel en el ángulo medio) y rizado fino repartido alrededor del viento.
- El agua recibe la **niebla por altura** y la **luz volumétrica** (hasta su superficie), como el resto de la escena.

### Mundos grandes
- **Origen flotante**: a más de 2 km de la cámara el mundo se desplaza en pasos de 1024 m. Se desplazan entidades, cuerpos de Jolt (con su velocidad), partículas, audio (sin saltos de Doppler), cinemáticas, secciones de bloques, sonda de reflexión y caches del renderizador; la navegación convierte en sus consultas sin rehacer la malla; los bloques guardan coordenadas absolutas. La escena guarda `origin` y posiciones relativas (sin perder precisión); deshacer, Play y abrir escenas vuelven a alinear. El Inspector muestra la *Posición real*.
- Lua: `Scene.origin()`, `Scene.toAbsolute(pos)`, `Scene.toLocal(x, y, z)` y `function Script:OnOriginShift(offset)`.

### Editor
- **Componente Profiler** (Add Component → Depuración): FPS medio y mínimo, CPU (ms y %), GPU (ms por timestamps y %), nombre de la GPU, RAM y gráfica; esquina, tamaño y opacidad configurables.
- **Importación con progreso**: ventana con el archivo, la etapa y el porcentaje real (assimp informa de su avance); cola de importación de 2 en 2.
- **Reimportar (combinar mallas)** en el clic derecho de un modelo: junta por material las piezas de modelos muy troceados (una palmera pasa de ~70 objetos a 2), rehace sus instancias en la escena conservando transformaciones, materiales y Static, y guarda una copia del original en `Library/ReimportBackups`. Los modelos nuevos con más de 16 piezas se combinan solos al importarlos.
- **Miniatura del proyecto en el Hub**: se captura la vista Escena en `Library/thumbnail.png` al abrir el proyecto y al guardar la escena.
- **Botón Gizmos** (tecla G) en la barra de la vista Escena: oculta los iconos y ayudas (luces, cámaras, decals, física, cinemáticas, agua y asas de colliders). El gizmo de mover, rotar y escalar se queda, y la navegación sigue con su botón Nav.
- MCP: herramientas `performance_stats` y `reimport_model`.
- Arrastrar un material con varios objetos seleccionados: el Inspector no cambia (se abre al soltar sin arrastrar) y el material se aplica a todos.

### Juego exportado
- **Carga de escenas por etapas** con pantalla de carga: leer la escena, modelos en otro hilo, subida a la GPU, física/navegación/scripts. También con `Scene.load()`.
- **Mensaje claro** si la GPU se queda sin memoria de vídeo (en vez del código de Vulkan).
- **Cámara orbital por defecto** si la escena no tiene ninguna Camera.
- El reagrupado de modelos antiguos y el static batching evitan escenas que antes agotaban la VRAM.

### Notas
- El agua sigue siendo Gerstner (24 ondas), no un océano FFT.
- Los scripts que guardan posiciones del mundo en variables deben usar `OnOriginShift` (o `Scene.toAbsolute` al guardar partidas).
- Un objeto marcado Static no debe moverse, ocultarse ni cambiar de material por script en el juego exportado: su malla va dentro del lote.
