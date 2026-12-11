## 🚀 Cramion 3.1 ya está aquí

Tres mejoras de rendimiento: C++ que recarga en segundos, escenas grandes con casi el doble de FPS y juegos que no se descomprimen al abrir.

**⚡ Recarga rápida de C++**
Solo se compila lo que cambió, en paralelo y sin trabar el editor. En Horizonz, cambiar un `.cpp` pasa de más de 12 minutos a unos 10 segundos. El juego exportado sigue compilando con `-O2`.

**🐞 Depurar C++**
Modo Depurar, botón "Adjuntar depurador" para VS Code y Visual Studio, e Inspector en vivo: en Play ves y cambias los `Property<T>` del script al momento.

**🧵 El hilo principal, a la mitad**
La física y el render ya no recorren lo que está quieto, y la lista del render se reparte entre hilos. En una escena de 15 800 objetos, de 10 a 19-20 FPS, y se ve igual.

**📦 Juegos sin descomprimir**
El juego lee sus assets directamente del paquete: el primer arranque es 5 s más rápido y ocupa 1,45 GB menos en disco. En Android se lee dentro del APK.

⚠️ **Ojo**: el editor compila los scripts con `-O1` (para ver las variables en el depurador, usa el modo Depurar) y la primera exportación compila todo una vez. Si un script lee la carpeta de datos del juego, la exportación lo detecta y descomprime como antes. Sale solo para Windows.

📥 El editor te avisa solo para actualizar, o descárgalo en GitHub: https://github.com/MantraxStudios/Cramion/releases/latest
