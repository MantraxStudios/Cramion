# NOTAS-V3-base: banner del juego a pantalla completa + dominio nuevo

Rama `v3-base` (desde main dd0e5ca). Dos cambios hechos a mano antes de lanzar la tanda 3.0.

## Entrada de changelog

### Banner del juego a pantalla completa
- **El banner del arranque del juego (CramionPlayer exportado) llena toda la ventana**: antes se dibujaba "ajustado" (contain) sobre un gris azulado (`{12, 14, 17}`) y, al maximizar o en pantallas que no son 16:9, se veian **franjas azuladas** a los lados o arriba y abajo. Ahora se escala para **cubrir** la ventana (cover) sin recortar nunca la parte central de la imagen (el 60 % del centro, `kBannerSafeArea`, siempre cabe), y lo que quede fuera se pinta del **color del borde de la imagen** (media de los pixeles del borde, con su alfa sobre negro): con el banner del motor, negro; con un banner propio de color, ese color. Sin franjas en 16:9, 16:10, 4:3, 21:9, maximizada con barra de tareas ni en movil en horizontal; en proporciones extremas (32:9, movil en vertical) la imagen llena un lado y el resto es del color del borde.
- Igual en los tres caminos que lo pintan: la ventana de GDI+ del arranque en Windows (`LoadingScreen.cpp`, con `WrapModeTileFlipXY` para que el filtrado no oscurezca el borde), la de X11 en Linux y el banner dibujado con ImGui/Vulkan mientras carga la escena (`PlayerMain.cpp`, tambien en Android).
- Codigo comun en `LoadingScreen.h`: `bannerFillRect(ventana_w, ventana_h, imagen_w, imagen_h)` y `bannerEdgeColor(rgba, w, h)`; `LoadingScreen::background()` da el color calculado para que el player use el mismo.
- Pruebas: `CramionBannerTests` (nueva, etiquetas `rapidos editor`): rectangulo centrado, proporcion conservada, cubre la ventana en 10 tamanos habituales sin recortar el centro, tamanos nulos, y color del borde (negro, de color, transparente, 1x1, sin imagen). 17/17 OK.

### Dominio nuevo: cramion.faset.lat
- La web, la Store, la API de paquetes, las comprobaciones de actualizacion y los enlaces del motor pasan de `cramion.mantraxtools.store` (ya no existe) a **`cramion.faset.lat`** (commit 83e881c: `EditorApp.cpp`, `EditorHub.cpp`, `EditorMcp.cpp`, `EditorPackageManager.cpp`, `Update.h`, `README.md`, `TRADEMARK.md`, `cmake/PackageRelease.cmake`, `cmake/PackageReleaseLinux.cmake`, `docs-src/pages/paquetes.html`, `docs/manual/paquetes.html`, `docs/store/store.js`, `web-api/README.md`, `web-api/cramion.env.example`, `web-api/server-start.sh`). Era el cambio que estaba sin commit en la rama horizonz-1031.

## Archivos tocados (banner)
- `CramionEditor/src/LoadingScreen.h`, `CramionEditor/src/LoadingScreen.cpp`, `CramionEditor/player/PlayerMain.cpp`
- `CramionEditor/tests/BannerTests.cpp` (nuevo), `CramionEditor/CMakeLists.txt`, `cmake/CramionTests.cmake`

## Compilacion y pruebas
- Windows Release (build-rm de v3-base): todo compila (CramionPlayer, CramionEditor y las pruebas); `ctest -R CramionBannerTests` 1/1.
- Android: el banner del player usa el mismo `bannerFillRect` (el stub de `LoadingScreen` de Android da fondo negro); lo compila la build de la release.

## Que probar a mano (GPU/ventana)
- Exportar un juego y arrancarlo en ventana, maximizado y a pantalla completa: el banner debe llenar todo, sin franjas azuladas, y el logo y el texto centrados y enteros.
- Un juego con banner propio de color: el fondo que asome debe ser del color del borde de ese banner.
- Android en vertical y en horizontal.

## Riesgos
- Con un banner propio cuyo texto llegue a los bordes, en ventanas muy alejadas de su proporcion se recorta lo que quede fuera del 60 % central (antes se veia entero con franjas). Es lo que se busca (pantalla completa); el centro nunca se recorta.
