# Cramion 4.0.0

**Dos motores en uno.** El realista da un paso más: mallas de millones de triángulos sin preparar nada, cristales y pintura que reflejan la escena, fuego y humo con volumen y agua con el color de un río. Y hay uno nuevo con el aspecto de la primera PlayStation, que se cambia con el juego en marcha. Los proyectos que ya tienes se abren igual.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `7345d9163cc1779619594fca75febf59703b77a6d70e664a17d5760cde946be8`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Pipeline PSX
- **La misma escena, como en 1994**: 240 líneas, vértices que tiemblan, texturas que se tuercen, luz por vértice y 32 768 colores. Se cambia en marcha desde el editor, un script o la consola.
- **26 mandos**, un **tope de triángulos por modelo** y, si los quieres, los fallos de la consola: sin Z-buffer y con punto fijo.
- **Su propio post-procesado**: cinta de vídeo, dos tintas, estela, ondas, niebla de cada escena, 20 o 30 imágenes por segundo... y ocho presets.
- **Cuesta muy poco**: una escena de 4,4 ms de GPU baja a 0,3 (RTX 4060 Ti, 1280 × 720).

## Geometría virtualizada
- **Cada trozo de un modelo elige su detalle**, fino de cerca y simple a lo lejos, sin saltos. También en las sombras del sol.
- **Se prepara sola** en segundo plano. Cien rocas con 400 millones de triángulos: de 79,6 a 8,1 ms de GPU (RTX 4060 Ti, 1080p).

## Luz y reflejos
- **El vidrio refleja la escena de verdad**, también lo que hay detrás de la cámara. Con trazado de rayos.
- **La pintura de un coche también**: su barniz antes solo reflejaba el cielo.
- **Las cosas tocan el suelo**: vuelve la sombra fina del contacto con la luz rebotada por rayos.
- **La exposición automática llega siempre al mismo sitio.**

## Fuego y humo
- **Con volumen y simulados en la gráfica**: hoguera, antorcha, chimenea, humo negro, coche ardiendo, explosión y más. Alumbran, hacen sombra, los mueve el viento y se reflejan.

## Agua y bosques
- **Color natural**: el agua sale del color de lo que lleva. Ocho aguas hechas, del torrente al lago glaciar.
- **Hasta ocho especies de árboles a la vez**, y los lejanos cuestan una parte de lo que costaban.

## De cerca
- **Los personajes que tienes delante se animan a todos los frames**, y los lejanos ya no van a saltos.
- **Las texturas de cerca salen nítidas** con DLSS y FSR, y muy de cerca ganan grano y relieve.

## Plantillas nuevas
- **Acción en primera persona**, **acción en tercera persona** y **Mundo: valle del río**, un valle de bosque de 2 × 2 km.

## Arreglos
- **Un vehículo con las seis congelaciones puestas ya no cierra el juego.**
- **El metal del arma en primera persona ya no sale negro** y, con IK, la mano que la agarra no se queda atrás al andar.

## Cambios a tener en cuenta
- **Las 13 plantillas de antes se van; queda *Vacío*.** Los proyectos que hiciste con ellas no cambian.
- **La geometría virtualizada viene encendida.** Se apaga con `virtual_geometry`. No se usa en personajes, transparentes, móvil ni en gráficas sin mesh shaders.
- **Con trazado de rayos, los rincones y los contactos salen algo más oscuros que antes.** Se ajusta con `render.ao.Contact`.

El detalle completo está en `CHANGELOG.md`.
