# Cramion 3.0.2

**El juego ya no se traba al abrir y DLSS ya no se va a negro.** Son arreglos de la 3.0. Los juegos exportados abren con una ventana de arranque, como la de Unreal: el banner, el nombre del juego y una barra de progreso. La escena carga en la mitad de tiempo y el juego aparece cuando ya va fluido. DLSS ya no deja la pantalla en negro cuando el presupuesto adaptativo baja la resolución, ni va más lento que sin él.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `beed5dfb821353ae3dc9030c00fe09e8925accf19d82c941da306222cde541c6`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### Ventana de arranque en los juegos
- **En Windows, el juego abre con una ventana de arranque**: el banner, el nombre y la versión del juego, lo que se está cargando y una barra de progreso. Va en su propio hilo, así que responde aunque el juego esté ocupado. Antes, la ventana del juego salía en seguida y se quedaba congelada mientras cargaba.
- **La ventana del juego aparece cuando ya va fluido**: el juego arranca tapado y se muestra cuando ya pasaron los primeros frames, que son los más pesados. Antes, el primer frame se quedaba congelado a la vista (3 s en un proyecto grande).
- **En Android**, el banner y la barra salen en cuanto hay pantalla, también mientras se compilan los shaders. Antes, la pantalla se quedaba negra.
- Cerrar la ventana de arranque cierra el juego. Con la variable de entorno `CRAMION_NO_SPLASH=1`, el banner sale dentro de la ventana del juego, como antes.

### La escena carga en la mitad de tiempo
- Los modelos se leen con varios hilos (antes, con uno solo) y se suben a la GPU con más hilos mientras dura la carga. La navegación y los bloques ya no congelan la ventana mientras se preparan.
- En un proyecto de 993 modelos, la escena está lista a los 14 s (27 s con la 3.0.1) y el juego se ve, ya fluido, a los 18 s.
- El presupuesto adaptativo ya no baja la resolución por culpa de los frames de la carga.

## Arreglos
- **DLSS ya no deja la pantalla en negro.** Con DLSS a resolución nativa (DLAA), cuando el presupuesto adaptativo bajaba la resolución, DLSS rechazaba cada frame y no se veía nada. Ahora el motor cambia al modo de DLSS que admite esa resolución (Calidad en vez de DLAA). Y si FSR 3 o DLSS fallan, ese frame lo hace el TAA del motor en vez de quedar en negro.
- **DLSS ya no va más lento que sin él.** A resolución nativa, DLSS es DLAA, que cuesta más que el TAA. Elegir DLSS o FSR 3 desde el juego (`Graphics.upscaler`) con la resolución en Nativa pasa ahora a Calidad, como ya hacía el editor.

## Cambios a tener en cuenta
- **El juego corre unos frames antes de verse**: `start` y los primeros `update` de los scripts pasan con la ventana de arranque delante, y la entrada del jugador les llega cuando el juego ya se ve.
- **`Graphics.upscaler` = `"dlss"` o `"fsr3"`** con la resolución en Nativa la pasa a Calidad. Para DLAA, pon `resolution` = `"native"` después.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
