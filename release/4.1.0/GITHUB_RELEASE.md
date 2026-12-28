# Cramion 4.1.0

**Agua, lluvia, líquidos y golpes de espada que se mueven como los de verdad, y un coche para conducir.** Los proyectos de la 4.0 se abren igual. Incluye los arreglos de la 4.0.1, que no se publicó aparte.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `858b6da6e9474a6351153985c030d7fb14d1cbe5b2ad0bb33acb7f0041375193`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo
- **Agua**: la espuma ya no se estira ni deja rastro con DLSS, FSR, TAA o desenfoque de movimiento, y tiene otra forma: una red de huecos redondos.
- **Lluvia**: gotas del tamaño y la velocidad de las reales, alumbradas por las farolas cercanas, con cortinas de agua a lo lejos.
- **Estela de arma** (`WeaponTrail`): el corte que deja una espada en el aire. Se enciende sola con la velocidad y tiene cuatro estilos: Acero, Energía, Fuego y Hielo.
- **Líquidos**: mojan lo que tocan, dejan sombra de su color y cáusticas, y solo hacen espuma donde golpean. La lava tiene costra y grietas.
- **Plantilla Coche hiperrealista**: un deportivo en un estudio y en una carretera de costa, con ocho pinturas, modo foto y path tracing en tiempo real.

## Arreglos
- **Un juego ya no se cierra en los primeros segundos por culpa de un shader** que acaba de compilarse. Pasaba desde la 2.6.3.
- **Se puede exportar sin el código fuente de los scripts.** Se elige en la configuración de compilación; por defecto se sigue incluyendo.
- **Los bosques cuestan un tercio menos con trazado de rayos** en las RTX de la serie 40 en adelante.
- **El borde mojado de las caletas** ya no sale a triángulos.
- **La carga y los avisos de error del juego** salen en el idioma del sistema, y avisa si no cabe en el disco.
- **El óxido de los contenedores** de la plantilla en tercera persona ya no se repite.

## Cambios a tener en cuenta
- **La lluvia, la espuma y los líquidos cambian de aspecto** en las escenas que ya tienes.
- **El coche es CC BY 4.0**: si lo usas en tu juego, deja a su autor en los créditos (`Assets/CREDITOS.txt`).

El detalle completo está en `CHANGELOG.md`.
