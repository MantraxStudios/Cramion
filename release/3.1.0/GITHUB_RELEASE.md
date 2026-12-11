# Cramion 3.1.0

**Recargar C++ tarda segundos, las escenas con miles de objetos van casi al doble de FPS y los juegos ya no se descomprimen al abrir.** Al cambiar un script de C++ solo se compila lo que cambió, en paralelo, y llegan el modo Depurar, *Adjuntar depurador* y el Inspector en vivo en Play. El hilo principal hace la mitad de trabajo en escenas grandes, sin cambiar lo que se ve. Y el juego exportado lee sus assets directamente del paquete: el primer arranque es más rápido y el juego ya no ocupa el disco dos veces.

## Descarga

- `Cramion-win64.zip`: descomprime y abre `CramionEditor.exe`. Si ya tienes Cramion, el actualizador te avisa solo.
- SHA-256 de `Cramion-win64.zip`: `6543b188738893920adbb3769ee4f5de66a2d9a7d9dca72556cde5cfc3fe21cb`
- `Cramion-win64.zip.sha256` y `Cramion-win64.zip.sig`: el SHA-256 y la firma Ed25519 del zip, que comprueba el actualizador.

## Lo nuevo

### Recarga rápida de C++
- **Solo se compila lo que cambió**: cada `.cpp` guarda su objeto compilado y solo se vuelve a compilar si cambia él o una cabecera que incluye. Guardar sin cambios no recompila nada.
- **En paralelo y sin trabar el editor**: varios procesos a la vez, con prioridad baja y la cabecera del SDK precompilada. La compilación se puede cancelar desde la barra del editor de código.
- **El editor compila con `-O1`**, y el juego exportado, siempre con `-O2`, como antes.
- En Horizonz (54 `.cpp`), cambiar un archivo pasa de más de 12 minutos a **unos 10 segundos**. La DLL del juego exportado es la misma que antes, instrucción a instrucción.

### Depurar los scripts de C++
- **Modo Depurar** (`-O0 -g`): mientras haya un depurador conectado, las llamadas a los scripts no se cortan por el tiempo máximo.
- **Adjuntar depurador**: escribe el `.vscode/launch.json` con el proceso de los scripts y sus símbolos, para VS Code (CodeLLDB) y Visual Studio.
- **Inspector en vivo**: en Play, el Inspector enseña los `Property<T>` del script tal como están en ese momento, y lo que cambias ahí le llega al script al instante.

### El hilo principal en escenas grandes
- **La física y RenderSync ya no recorren lo que está quieto**, y los objetos sin esqueleto pasan a la lista del render en varios hilos.
- **La lista de objetos del render se arma en varios hilos**, y los lotes que caen enteros fuera de la vista ni se graban.
- En una escena de 30 000 entidades (unos 15 800 objetos), con un Ryzen 7 5700X, el hilo principal baja de 96 a 52 ms: **de 10 a 19-20 FPS**, con la misma imagen. Con solo dos hilos de trabajo, de 10 a 17 FPS.
- El player gana `--cvar`, `--profile` y `--shot` para medir y capturar el juego sin el editor, e Insights enseña zonas nuevas dentro del render y de la física.

### Juegos que no se descomprimen al abrir
- **El juego exportado lee sus assets directamente del `.crpack`** (modo directo, el de por defecto): el primer arranque no espera a descomprimir y el juego no se copia al disco. Cada archivo se verifica al leerlo.
- En un proyecto de 993 modelos, el primer arranque llega a la escena **5 s antes** (12,4 s frente a 17,7 s) y el juego ocupa **1,45 GB menos** en disco.
- **En Android** se lee dentro del APK, sin copiar nada.
- Si el paquete no se puede leer, el juego vuelve solo a descomprimirlo, como antes. La opción **Leer el paquete** (*Directo*, *Extraer* o *Directo siempre*) está en *Configuraciones de compilación*.
- `cramion_pack_tool` exporta un juego para Windows sin abrir el editor.

## Arreglos
- **Poses en paralelo** (`anim.ParallelPoses`): con dos poses aplazadas o más, los hilos de trabajo leían listas vacías o fuera de ellas.

## Cambios a tener en cuenta
- **El editor compila los scripts con `-O1` y la depuración solo de líneas**: corren algo más lentos en el Play del editor que en el juego exportado, y un depurador sin el modo Depurar ve la pila y las líneas pero no las variables. `script.cpp.EditorOptimization = 2` compila como el juego.
- **La primera exportación con la 3.1 compila todos los scripts una vez**: el juego exportado se compila en su propia carpeta, con su propia caché.
- **`Library/CppScripts/obj`** guarda los objetos compilados (en Horizonz, de 119 a 363 MB). Se puede borrar sin perder nada.
- **Scripts que leen la carpeta de datos del juego** (`Games/<juego>`): en modo directo esa carpeta no tiene los assets. Al exportar, si un script parece leerla, el juego sale con *Extraer*, como hasta ahora, y el resumen lo dice.
- **El `.crpack` queda abierto mientras corre el juego**: para actualizarlo, renómbralo y reemplázalo en vez de sobrescribirlo.
- **Los vídeos dentro del paquete se sacan a disco la primera vez que se ven**, así que esa primera reproducción puede dar un tirón.
- **Linux**: esta versión sale solo para Windows.

El detalle completo está en `CHANGELOG.md`.
