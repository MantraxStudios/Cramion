## 🚀 Cramion 3.0.1 ya está aquí

Arreglos de la 3.0: nubes sin temblor y una cámara propia para la IA.

**☁️ Nubes sin temblor**
Las nubes temblaban sin TAA (FSR 1, escalado apagado, la segunda vista del editor) o cuando el presupuesto adaptativo bajaba sus pasos, y solo paraban al cambiar la calidad gráfica. Ya no: con la cámara quieta, los píxeles de nube que cambian de un frame a otro bajan del 35 % al 0,01 %. Su sombra en el suelo tampoco parpadea.

**🤖 La IA tiene su propia cámara**
Con el MCP, `screenshot` dibuja desde una cámara aparte, que `set_camera` y `select` colocan: puedes seguir moviéndote por el editor mientras la IA trabaja. Con `source: "game"` captura lo que ve el jugador en Play, y con `source: "window"`, la ventana entera como antes.

**🌐 Dominio nuevo**
La web, el manual, la Store y el actualizador pasan a https://cramion.mantraxstudios.com (el de antes sigue funcionando).

⚠️ **Ojo**: `screenshot` solo captura la ventana si se pide con `source: "window"`. Esta versión sale solo para Windows.

📥 El editor te avisa solo para actualizar, o descárgalo en GitHub: https://github.com/MantraxStudios/Cramion/releases/latest
