## 🚀 Cramion 3.1.1 ya está aquí

Arreglo de la 3.1: los modelos ya no parpadean al acercarte o alejarte.

**🔍 LODs sin parpadeo**
En las GPU con mesh shaders (como las RTX), cada cambio de nivel de detalle dejaba el modelo lleno de huecos durante un tercio de segundo, y al hacer zoom parecía que parpadeaba. Ahora pasa de un nivel a otro con un fundido suave. En la prueba, el peor frame baja del 69 % de huecos al 0,002 %.

**🎚️ Sin saltos de nivel en nivel**
Un modelo a la distancia justa de un cambio ya no salta adelante y atrás: el nivel más simple entra un poco más lejos que el que lo devuelve. Y los personajes también funden al cambiar de nivel.

⚠️ **Ojo**: un modelo pasa a un nivel más simple algo más lejos que antes. Esta versión sale solo para Windows.

📥 El editor te avisa solo para actualizar, o descárgalo en GitHub: https://github.com/MantraxStudios/Cramion/releases/latest
