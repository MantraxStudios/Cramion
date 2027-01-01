# Cramion 4.2.0

**Mucho más rápido en mundos con muchos objetos, y juegos que abren en segundos.** Los proyectos de la 4.1 se abren igual. Las cifras son de un Ryzen 7 5700X con una RTX 4060 Ti, con la misma escena en las dos versiones.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `9093ddf6b93bf30ba657e604012368e8c983141fe5c66f092cfabde6933347df`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Más FPS
- **Lo que no cambia ya no se rehace en cada frame.** La lista de objetos y sus dibujos se conservan, y a la GPU se copia solo lo que se mueve. Una ciudad de 30.000 objetos pasa de unos 40 a unos 150 FPS.
- **Los dibujos se graban entre varios hilos**, los de la geometría y los de las sombras del sol.
- **Niveles de detalle para objetos rígidos**: edificios, coches y muebles se simplifican a lo lejos conservando la silueta, sin abrir grietas entre piezas.
- **Las sombras del sol** de lo que se mueve van encima de las guardadas, y las lejanas se rehacen a trozos, sin tirones.
- **El agua solo se calcula cuando se ve**, y la luz indirecta, las nubes y el aire volumétrico cuestan menos.

## Carga
- **Un juego grande abre en unos 4 segundos en lugar de 20** a partir de la segunda vez (TITAN OF FURY, 31.000 objetos y 7 GB).
- **El paquete lleva hecho lo que antes se calculaba al abrir**: niveles de detalle, grupos de triángulos, shaders de los materiales y el índice de assets.
- **Los shaders del motor se compilan en varios hilos**, y con *Extraer* el paquete se descomprime a la vez.
- **Archivos que leen los scripts** (`pack_loose`): si tus scripts abren archivos por su cuenta, apúntalos en la configuración de compilación. El juego saca a disco solo esos y lee el resto del paquete.
- **Al actualizar un juego** solo se descomprime lo que cambió.
- **World Partition** empieza con lo que hay cerca de la cámara; lo demás se prepara mientras se juega.

## Cambios a tener en cuenta
- **La primera vez que abres un proyecto** se calculan sus niveles de detalle en segundo plano. Mientras terminan, los FPS son más bajos.
- **Con path tracing en tiempo real los FPS casi no cambian**: ahí manda la gráfica. Sí mejora la carga.
- **Vuelve a exportar tu juego** para que el paquete lleve lo nuevo.
- Cada mejora del renderizador se puede apagar para comparar (`render.PersistentActors`, `render.ParallelRecording`, `render.MovingShadows`...). Ver *Insights* en el manual.

El detalle completo está en `CHANGELOG.md`.
