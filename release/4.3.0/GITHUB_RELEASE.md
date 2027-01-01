# Cramion 4.3.0

**El mar por dentro y la lluvia, como tienen que ser.** Los proyectos de la 4.2 se abren igual.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `90282b9cc6c28b4aa464717404420ff1b897d19292ad7a7be2e0b81ac80c0b6d`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Agua
- **Dentro del agua hay luz.** Las linternas y los faroles alumbran el agua, se ve su haz, y la luz se pierde según lo que recorre.
- **Desde lo hondo ya no se ve siempre la superficie**: de lejos solo queda una claridad, y el sol deja de verse como un foco.
- **Lo medio hundido ya no se ve blanquecino** con el trazado de rayos: los rayos cuentan el agua del mar y de los lagos.
- Con nubes, el agua de debajo y su superficie ya no se separan en una raya recta, y con tormenta no hay rayos de sol.

## Lluvia
- **No atraviesa techos.** El mapa de lo que tapa la lluvia sigue a la cámara, se rehace mientras llueve y cuenta el suelo y los objetos rígidos que se mueven. Con viento, entra por un lado del alero y deja seco el otro.
- **Ni el agua.** Las gotas acaban en la superficie, salpican y la pican con ondas. Debajo no llueve, y el fondo del mar y de los lagos no tiene charcos.
- **Gotean los bordes** de tejados, puentes y toldos.
- **La pantalla se moja.** A la intemperie caen gotas en la lente, que doblan la imagen y resbalan; bajo techo se seca. Viene activada.
- Una gota que pasaba pegada a la cámara ya no sale como una raya blanca gruesa.

## Cambios a tener en cuenta
- **Para quitar las gotas de la pantalla**: *Lente > Lluvia en la pantalla* (`rain_on_lens`, y la cantidad en `rain_on_lens_amount`), o `render.RainOnLens` para todo el juego.
- **Vuelve a exportar tu juego** para que lleve lo nuevo.
- **Todavía no**: los árboles de la vegetación no resguardan de la lluvia, los haces de luz bajo el agua no tienen sombras, los ríos no cuentan en el trazado de rayos, y con DLSS algunos bordes bajo el agua se ven algo dentados.

El detalle completo está en `CHANGELOG.md`.
