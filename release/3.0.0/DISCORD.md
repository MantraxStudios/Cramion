## 🚀 Cramion 3.0 ya está aquí

Corrutinas, mezclador de audio, animación de juego, red con RPC, interfaz de juego y un render con capas, arma en primera persona y HDR. Junta lo que se preparó para la 2.8 con lo nuevo de la 3.0.

**📜 Scripts**
Corrutinas e `invoke` como en Unity (también en Visual Scripts y Blueprints), `Time.timeScale` para la cámara lenta y la pausa, un orden de ejecución estable y `Debug.drawLine` y compañía para ver lo que hace tu juego.

**🔊 Audio**
Mezclador con buses, efectos (filtros, compresor, reverb, limitador), envíos, ducking, instantáneas y una ventana con vúmetros.

**🏃 Animación**
Capas con máscara de huesos y aditivas, root motion, eventos y curvas en los clips, montages y formas de mezcla (caras) dibujadas en la GPU. Y juntas de física completas: bisagras, correderas, muelles y 6DOF.

**🎨 Render**
Capas y Culling Mask, arma en primera persona que no atraviesa paredes, contornos de juego, HDR10, NVIDIA Reflex y AMD Anti-Lag 2, LUT `.cube`, sondas de reflexión con caja, GTAO, niebla en lo transparente y terreno con agujeros para cuevas.

**🖱️ Interfaz del juego**
Giro y escala, navegación con teclado y mando, rellenos radiales, máscaras con forma, texto con iconos y enlaces, y tweens.

**🌐 Red y navegación**
RPC por objeto, mensajes no fiables, replicación por deltas y "Jugar en red" desde el editor con hasta 8 jugadores. NavMesh horneada con enlaces, áreas con coste y tipos de agente.

**🧰 Editor**
Prefabs anidados y variantes, selección por recuadro, ajuste a vértice y a superficie, Consola nueva, atajos configurables y un grafo de dependencias para borrar sin romper nada.

**🔒 Seguridad**
Actualizaciones solo por HTTPS y con su SHA-256 comprobado, y el código C++ de los paquetes de la Store no se compila sin tu permiso.

**📱 Android**
Presupuesto de RAM, informes de cierre con el permiso del jugador, texturas ASTC/ETC2 y vibración del mando.

**🛠️ Arreglos**
El banner del juego llena la pantalla (adiós a las franjas azuladas al maximizar) y los sonidos ya no se cortan al final.

⚠️ **Ojo**: los atajos del editor miran ahora los modificadores exactos (`Mayus+W` ya no es `W`) y arrastrar en un sitio libre de la Escena hace un recuadro de selección. Tus escenas y proyectos cargan igual. Esta versión sale solo para Windows. La web pasa a https://cramion.faset.lat

📥 El editor te avisa solo para actualizar, o descárgalo en GitHub: https://github.com/MantraxStudios/Cramion/releases/latest
