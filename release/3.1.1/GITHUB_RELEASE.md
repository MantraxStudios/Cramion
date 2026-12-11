# Cramion 3.1.1

**Los modelos ya no parpadean al acercarte o alejarte.** Es un arreglo de la 3.1. En las GPU con mesh shaders (como las RTX), cada cambio de LOD dejaba el modelo lleno de huecos durante un tercio de segundo; ahora pasa de un nivel a otro con un fundido. Además, un modelo a la distancia justa de un cambio ya no salta de nivel en nivel, y los personajes también funden.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `ca1ff1102e07f1a9b1428427a23090735990197a1fcf9cbb1882def55e97d9b4`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### Cambios de LOD suaves
- **Histéresis**: un nivel más simple entra alrededor de un 18 % más lejos que el que lo devuelve. Con la cámara parada a la distancia de un cambio, o con un zoom que va y viene un poco, el modelo ya no salta de un nivel a otro.
- **Un fundido que vuelve atrás** (acercarte y alejarte antes de que termine) sigue desde donde iba, en vez de empezar otro de golpe.
- **Los personajes también funden** al cambiar de nivel, como los modelos estáticos. Antes saltaban de golpe.
- `cramion_render_bench --lod-zoom`: aleja la cámara de un modelo con LODs, la trae de vuelta y la hace ir y venir deprisa alrededor de un cambio de nivel, y cuenta los huecos en cada frame. Con `--skinned` prueba un personaje.

## Arreglos
- **El parpadeo de los LODs con mesh shaders.** En los modelos estáticos importados, en las GPU con mesh shaders, al cambiar de nivel no se dibujaba el que salía y el que entraba salía recortado. En cada cambio faltaba hasta el 69 % del modelo durante 0,35 s. Ahora se dibujan los dos, cada uno con su parte de la trama: en la prueba, el peor frame baja del 69 % de huecos al 0,002 %.
- **Modelos sin texturas**: ya no se vuelven a subir enteros a la GPU cada vez que su tamaño en pantalla cruza un umbral del streaming de texturas.

## Cambios a tener en cuenta
- **Un modelo pasa a un nivel más simple algo más lejos que antes** (por la histéresis), así que en escenas con muchos objetos se pueden dibujar algunos triángulos más. El error máximo (`lod_pixel_error`) sigue mandando.
- **Durante un fundido (0,35 s) se dibujan los dos niveles**, ahora también en los personajes. `CRAMION_LOD_FADE=0` quita el fundido, como antes.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
