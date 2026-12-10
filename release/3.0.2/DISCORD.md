## 🚀 Cramion 3.0.2 ya está aquí

Arreglos de la 3.0: el juego ya no se traba al abrir y DLSS ya no se va a negro.

**🪟 Ventana de arranque**
Los juegos exportados abren con una ventana como la de Unreal: el banner, el nombre del juego y una barra de progreso con lo que se está cargando. Va en su propio hilo, así que nunca se congela, y la ventana del juego aparece cuando ya va fluido. En Android, el banner y la barra salen en cuanto hay pantalla, también mientras se compilan los shaders.

**⚡ Carga en la mitad de tiempo**
Los modelos se leen y se suben a la GPU con varios hilos. En un proyecto de 993 modelos, la escena está lista a los 14 s (antes, 27 s).

**🎮 DLSS arreglado**
Con DLSS a resolución nativa, la pantalla se iba a negro cuando el presupuesto adaptativo bajaba la resolución. Ya no: el motor cambia al modo de DLSS que la admite y, si algo falla, ese frame lo hace el TAA. Y elegir DLSS desde el juego ya no deja DLAA, que iba más lento que sin DLSS.

⚠️ **Ojo**: el juego corre unos frames antes de verse, y los scripts no reciben la entrada hasta que aparece. Esta versión sale solo para Windows.

📥 El editor te avisa solo para actualizar, o descárgalo en GitHub: https://github.com/MantraxStudios/Cramion/releases/latest
