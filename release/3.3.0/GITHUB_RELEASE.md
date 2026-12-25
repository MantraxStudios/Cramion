# Cramion 3.3.0

**Nubes, niebla, mar y campo como en un render de Blender.** Las nubes son volúmenes a la altura que quieras y se puede subir hasta ellas. La niebla tiene cuerpo, bancos y rayos de sol. Las olas rompen y se deshacen en la arena. El suelo no se repite, los arbustos tienen volumen y sombra, y los árboles son nuevos. No cambia ningún formato y no hay que tocar nada en los proyectos.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `8bed3152045d58b4d8f3d06904d6a1065c77cdc932ff2b8de4c00854c9a5355d`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## El editor
- **Como Blender, como Unreal o como Unity.** Eliges cómo se colocan las ventanas: las áreas de siempre, o paneles con pestañas que se arrastran y se acoplan, con los menús y las barras de cada uno.
- **Pregunta, guarda todo y se reabre donde estabas.** En *Ventana > Modo de la interfaz* o en *Editar > Preferencias > Interfaz*.

## Nubes
- **Cúmulos con relieve de coliflor**, base oscura, cima blanca y borde encendido a contraluz. Se dan sombra unas a otras y la luz rebota por dentro.
- **Con poca cobertura, cúmulos sueltos de buen tiempo**: base plana y orillas rotas en jirones.
- **También alumbran**: con el cielo medio cubierto las sombras quedan más claras, y el agua y los espejos reflejan las nubes.
- **A la altura que quieras**: base, grosor y cima en metros, de 0 a 12 000. Antes eran un fondo.
- **Se puede subir a ellas**, atravesarlas y verlas desde arriba. Una montaña asoma por encima.
- **Con pocas nubes cuestan un tercio menos que las de antes**; con el cielo medio cubierto, más o menos lo mismo.

## Niebla
- **Con volumen**: rayos entre los árboles, la sombra de una roca en el aire, un halo en cada farola.
- **Irregular y viva**: bancos y jirones que arrastra el viento, más espesa en las hondonadas.
- **Con el color de cada hora** y a la altura de tu mapa.

## Agua
- **Estela en todo lo que la cruza**: barcas, cajas, personas, titanes, y también lo que mueves sin collider. La espuma se queda detrás y se deshace a manchas; a los lados se abren las olas en V.
- **Un mar más real**: de lejos ya no es un espejo, el sol deja un camino ancho de brillos y el viento pasa a rachas.
- **Espuma y cáusticas nuevas**, sin el dibujo de celdas de antes.
- **El agua moja lo que toca**: roca y arena oscuras y brillantes hasta donde llega la ola.

## Playas
- **Olas que se arman, rompen y suben por la arena**, en series y cada una de su tamaño, según lo empinada que sea la playa.
- **La espuma nace donde rompen**, se abre en encaje y se deshace. No es una textura.
- **El agua y la arena se funden**, el fondo pinta el mar de turquesa y la arena se queda mojada.

## Campo
- **Las plantas y la hierba alta dan sombra**, y los arbustos son geometría: boj, jara, retama, romero, zarza, helechos, y ramas, hojarasca y piedras por el suelo. 21 especies nuevas, cada una con su casilla.
- **El suelo ya no se repite**, tiene relieve de cerca y trae 28 fotos de suelo de dominio público en seis juegos: templado, mediterráneo, montaña, volcánico, desierto y costa.
- **Árboles nuevos**: doce especies con hojas y cortezas escaneadas, seis árboles distintos de cada una. Cuestan menos que los de antes.

## Arreglos
- **Las montañas lejanas ya no se manchan de negro con el trazado completo.**
- **Un objeto dormido que mueves desde un script vuelve a avisar de sus choques.**
- **Las formas (blend shapes) se mueven también en los modelos con material propio**, y un personaje con muchas ya no gasta de más en las sombras.
- **Las piezas de huesos distintos que se tocan ya no salen cosidas** al importar un glTF: un molde que se abre, una boca cerrada.
- **El agua ya no cierra el juego en los móviles sin *dynamic rendering*.**
- **Las texturas ya no se quedan borrosas al llenarse la memoria de vídeo** con el trazado de rayos encendido, y el juego ya no se arrastra: si no cabe todo, las sombras del sol ceden sitio.
- **Cruzar un mapa grande con el trazado de rayos ya no para el juego** varios segundos cada vez que entra una tesela de terreno.
- **La luz rebotada y los reflejos ya no se vuelven lentísimos con la memoria de vídeo llena**, y los personajes quietos no gastan en los rayos.
- **La calidad automática cuida la imagen**: con DLSS, FSR 3 o el TAA del motor baja antes la resolución interna que los modelos y la luz.
- **Las hojas lejanas ya no salen blancas a contraluz** con el trazado completo.
- **Un sombreador propio puede dejar pasar la luz** (`s.translucency`): hojas, espigas, telas.

## Cambios a tener en cuenta
- **Los terrenos y los árboles que ya tenías se ven distintos sin tocar nada.** Para volver a lo de antes: *Sin repetición* apagada en el terreno y *Aspecto* en Clásico en los árboles. La forma, los choques y los archivos no cambian.
- **La maleza nueva está apagada en las escenas guardadas**; se enciende en el componente Hierba, especie a especie.
- **La niebla de las escenas guardadas tapa lo mismo que antes, pero ahora tiene luz, sombras y bancos suaves.** Con *Niebla: bancos* a 0 vuelve a ser lisa.
- **Con nubes, lo que está en sombra sale más claro y menos azul**: la luz del cielo es la del cielo con sus nubes.
- **El fondo del agua poco profunda sale algo más oscuro**: las cáusticas ya no suman luz de más.
- **Las barcas y lo ancho abren olas más altas.** Se baja con *Ondas al moverse*, y la espuma con *Estela*.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
