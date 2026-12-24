# Cramion 3.2.0

**Luz de cine, agua y praderas de verdad.** El sol hace sombra en todo el paisaje, el path tracing ya sirve para jugar en las GPU RTX, el agua se mueve como agua y la hierba es una pradera con flores, cardos y juncos. Las escenas, los prefabs y los juegos de antes cargan igual, y cinco de los siete juegos con los que se ha probado van entre un 12 y un 20 % más rápidos que con la 3.1.3; los otros dos, igual.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `a3abdd93cbd5995ec940cad385fef0a43fc6e32cc6d6ef312421fe0bec4a8b8f`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### Sombras del sol
- **Sombras en todo el paisaje, hasta 8 km.** Antes, más allá de 100 m todo quedaba a pleno sol: árboles sin sombra y montes que no tapaban nada. En un valle con 1600 bosques cuestan 0,7 ms por frame en una RTX 4060 Ti.
- **Lo que no sale en la imagen también da sombra**: el árbol que tienes a la espalda, el monte de al lado, la torre fuera de plano.
- **Los bosques dan la sombra de sus hojas.** En un pinar cerrado, con todos los árboles haciendo sombra, cuesta lo mismo que antes con solo los de alrededor.
- **Cascadas a tu medida.** La luz direccional tiene un grupo nuevo, **Cascadas (CSM)**: hasta dónde llegan, cómo se reparten, dónde acaba cada una y cuánto se mezclan. La ventana Configuración gráfica enseña qué cubre cada mapa.

### Path tracing en tiempo real
- **Trazado completo para jugar.** Sol, cielo, luces, rebotes y reflejos salen de caminos de luz, como en Cycles, y DLSS Ray Reconstruction limpia el ruido. Con el presupuesto adaptativo elige solo el modo de DLSS que llega a los FPS pedidos: 60 FPS en un valle grande con una RTX 4060 Ti.
- Hace falta una **GPU NVIDIA RTX** con el driver 580 o más nuevo. En las demás, la opción avisa y el juego sigue con el render de siempre.
- Se activa en Configuración gráfica, en el botón **Path Tracing** de la vista Escena o desde un script (`path_tracing_realtime`).

### Agua
- **Ondas de centímetros.** Al entrar, andar o correr, el agua se mueve lo que se mueve en la vida real. Las ondas chocan con muros, rocas y orillas, y rebotan; no atraviesan nada.
- **Olas que notan el fondo.** Se achican al llegar a poca agua, se levantan, rompen en la orilla y mueren en la arena.
- **Espuma de encaje** donde el agua rompe, en la orilla y alrededor de los objetos. Un lago en calma ya no lleva una banda blanca.
- **La cámara a medias ya no deja ver el vacío**: cada mitad de la pantalla se ve como toca, con olas o sin ellas.
- **Lo que flota se mece y no bota**, y dentro de una barca no se dibuja el agua.
- **Cuesta menos** en ríos, lagos, piscinas y bajo el agua.

### Hierba y plantas
- **Una pradera, no un felpudo**: matas de muchos tamaños, claros, hierba seca y briznas que se doblan con el viento.
- **16 plantas** que salen donde les toca: flores y cardos en el prado, helechos bajo los árboles, juncos en la orilla. El componente Hierba trae mezclas hechas y una lista a medida.
- **De lejos sigue siendo hierba**: donde acaban las briznas, el prado sigue con el mismo color y la misma luz, sin línea de corte.

### Árboles
- **Cortezas nuevas** de roble, pino, abeto y abedul, con relieve de verdad.
- **Abetos con agujas finas** y copa en punta.
- **Los árboles lejanos se parecen a los de cerca**, y ya no se ve a través de sus copas.

### Luz física y preset Fotorrealista
- **Luz física** (post-procesado, apagada por defecto): el color y la fuerza del sol salen de la misma atmósfera que dibuja el cielo, y lo lejano se vela como en una foto.
- **Fotorrealista**: un preset nuevo que lo junta todo, calibrado con un día despejado.

### Para tus modelos y animaciones
- **Niveles de detalle hechos a mano**: si el modelo trae piezas `_LOD1`, `_LOD2`…, el motor usa esas.
- **Clips por nombre**: un estado del Animator que nombra un `.cranim` del proyecto solo por su nombre ya no sale en pose T.
- **Compilar al parar** (`script.cpp.ReloadInPlay`): lo que guardas en Play se puede compilar al terminar.

## Arreglos
- **Con la tarjeta de vídeo llena, el juego ya no se hunde al cambiar de ajustes gráficos.** En una de 8 GB con el editor abierto, lo peor al encender el path tracing pasa de 82 a 38 ms.
- **La profundidad de campo cuesta entre cuatro y once veces menos** y ya no deja puntitos en lo desenfocado. Son unos 3 ms menos por frame en una RTX 4060 Ti.
- **La hierba y los abetos en sombra ya no salen negros.**
- **Los claros de un bosque ya no se corren lejos del origen**: salían árboles en los caminos.

## Cambios a tener en cuenta
- **De lejos hay más sombra.** Si una escena contaba con ese sol de más, sube la luz ambiente o quita *Sombras lejanas* en la luz direccional.
- **El agua se mueve menos.** Si quieres más, *Ondas al moverse* sube hasta 3.
- **Lo ligero flota más alto que antes.** Se ajusta con *Empuje*.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
