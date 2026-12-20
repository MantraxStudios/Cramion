# Cramion 3.1.2

**Niebla y polvo con distancias, niebla sin manchas con la GI, terreno limpio por debajo y un preset Épico.** El post-procesado ya deja elegir desde y hasta dónde hay polvo y niebla, así que lo cercano puede quedar nítido mientras el horizonte sigue velado. Las escenas de antes se ven igual: por defecto, las distancias son las de siempre.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `38977ea615272b47882c2b1cf09f90c04e2729cbc9430862ba85f32137f24f1c`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### Niebla y polvo con distancias
- **Polvo: desde / hasta (m)**: el polvo de la luz volumétrica solo está en ese tramo de distancia a la cámara, con los bordes fundidos (sin un corte visible). Por defecto, de 0 a 60 m, como antes; ahora puede llegar hasta 500 m. El rayo solo recorre ese tramo, así que todos sus pasos caen donde hay polvo.
- **Niebla: desde / hasta (m)**: la niebla por altura empieza a acumularse en "desde" y deja de hacerlo en "hasta" (0 = sin límite, el valor por defecto). La aplican lo opaco, el agua, el vidrio y los `.crshader` transparentes.
- Los volúmenes de post-procesado mezclan las distancias nuevas como el resto de los ajustes.

### Preset Épico
- **Épico**, en los presets del componente Post-procesado: luz de paisaje grande. Colores lavados y cálidos, sombras que no llegan al negro, bloom ancho solo en lo que de verdad brilla, exposición estable, rayos y polvo hacia el sol, y bruma que empieza a 40 m.

## Arreglos
- **Manchas negras sobre la niebla con la GI encendida.** La niebla se oscurecía con la visibilidad del cielo de la GI de pantalla en el punto que se mira, que tiene huecos en las siluetas y junto al terreno. En la niebla lejana eso dejaba manchas casi negras. Ahora esa visibilidad solo oscurece el aire cercano (hasta unos 40 m), donde sí importa: interiores y calles estrechas.
- **El terreno visto por debajo.** Los faldones que tapan las grietas entre LODs cuelgan varios metros en los trozos lejanos, y desde abajo se veían como una rejilla de paredes gruesas. Con la cámara por debajo de la superficie ya no se dibujan: solo se ve la superficie, como en otros motores. Las sombras no cambian.

## Cambios a tener en cuenta
- **Desde abajo, el terreno ya no tapa las grietas entre LODs**: mirando hacia arriba se puede ver alguna rendija fina entre trozos de distinto nivel.
- **Un "Polvo: hasta" más lejos alarga los rayos con los mismos pasos**, así que los rayos de sol dentro del polvo salen menos precisos.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
