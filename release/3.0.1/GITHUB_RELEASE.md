# Cramion 3.0.1

**Las nubes ya no tiemblan y la IA tiene su propia cámara.** Son arreglos de la 3.0. Las nubes ya no tiemblan, y antes había que cambiar la calidad gráfica para que pararan. Las capturas de la IA (MCP) salen de una cámara aparte y tu vista del editor queda libre. Y el motor estrena dominio: cramion.mantraxstudios.com.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `d89e7bc0b4de128286f8086ac3f55ad6b61e8f1d679a49ea01bf5e815fa3a40c`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### La IA tiene su propia cámara (MCP)
- **`screenshot` dibuja desde una cámara de la IA**, aparte de tu vista: puedes seguir moviéndote, seleccionando y editando mientras la IA trabaja.
- **`set_camera` y `select` mueven la cámara de la IA**, no la tuya. Tu vista solo se mueve si la IA lo pide expresamente (`editor: true` en `set_camera`, `focus_editor: true` en `select`).
- **`screenshot` con más opciones**: coloca la cámara y captura en una sola llamada (`position`, `target`, `fov`). También elige el tamaño (`width`, `height`) y de dónde sale la imagen: `game` es lo que ve el jugador en Play, `editor` la vista Escena y `window` la ventana entera, como antes.
- `editor_state` dice dónde está la cámara de la IA (`mcp_camera`).

## Arreglos
- **Las nubes ya no tiemblan.** Temblaban sin TAA (FSR 1, escalado apagado, la segunda vista del editor) o cuando el presupuesto adaptativo bajaba sus pasos, y solo paraban al cambiar la calidad gráfica. Con la cámara quieta, sin TAA y con 32 pasos, los píxeles de nube que cambian de un frame a otro bajan del 35 % al 0,01 %.
- **La sombra de las nubes en el suelo** ya no parpadea ni cambia al moverte.
- **Nubes con el editor abierto muchas horas**: su reloj ya no pierde precisión, así que ya no avanzan a saltos.
- **Sondas de reflexión con caja**: el motor activa en Vulkan los arrays de cubos que usan. Antes los usaba sin activarlos, algo que la especificación no permite y cuyo resultado depende del driver.

## Cambios a tener en cuenta
- **Dominio nuevo**: la web, el manual, la Cramion Store, la API de paquetes y el actualizador pasan a `cramion.mantraxstudios.com`. El de la 3.0.0 (`cramion.faset.lat`) sigue funcionando.
- **MCP**: `screenshot` solo captura la ventana del editor si se pide con `source: "window"`. Para capturar paneles (el Package Manager, el Inspector), la IA tiene que pedirlo así.
- **Linux**: esta versión sale solo para Windows. El paquete de Linux llegará aparte.

El detalle completo está en `CHANGELOG.md`.
