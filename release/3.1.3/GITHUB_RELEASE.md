# Cramion 3.1.3

**El agua reacciona al jugador.** Un personaje movido con un CharacterController ya salpica al caer y deja estela al cruzar ríos, lagos y el mar. Además, cada agua elige qué capas la mueven. Las escenas de antes cargan igual: por defecto, todas las capas mueven el agua.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `e7642108012ff8a41a62006f9e70105c95b9f7f4f04ede74ca5554c27e7e0843`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### El agua reacciona al jugador
- **Los personajes con CharacterController mueven el agua.** Antes, las ondas y estelas solo las hacían los colliders, los Rigidbody y los agentes de navegación, así que el jugador cruzaba el agua sin moverla. Ahora cuenta su cápsula: salpica al caer, deja estela al andar o nadar y, quieto dentro del agua, hace rebotar las ondas.

### Capas que mueven el agua
- **Capas que lo mueven** (componente Agua, grupo Física): solo las entidades de esas capas hacen ondas o sirven de obstáculo en esa agua. Por defecto, todas. Sirve para que la muevan el jugador y los enemigos, pero no, por ejemplo, las rocas del cauce o los disparos.

## Cambios a tener en cuenta
- **Los personajes ahora hacen ondas.** Si un juego ya las simulaba a mano para su jugador, saldrán dobles: quita la capa del jugador de "Capas que lo mueven" o el código propio.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
