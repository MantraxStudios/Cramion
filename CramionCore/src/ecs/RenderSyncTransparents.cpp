// Cramion 3.0 (v3-transparentes): niebla en lo transparente, orden entre
// familias y OIT opcional. Todo apagado por defecto: con los valores de
// fabrica se ve exactamente como antes.

#include "RenderSyncTransparents.h"

#include "CramionCore/cvar/CVar.h"

#include <CramionFX/vk/VulkanRenderer.h>

#include <algorithm>

namespace cramion::ecs {

namespace {
cvar::CVar<int> g_fog_on_transparents(
    "render.FogOnTransparents", 0,
    "Niebla en lo transparente (particulas, VFX, sprites, vidrio y agua) cuando no hay luz volumetrica: 0 solo el "
    "vidrio y el agua, cada uno con la suya; 1 y 2, la niebla de altura/distancia de lo opaco en todo. Con la luz "
    "volumetrica encendida todos llevan siempre el mismo aire que lo opaco",
    cvar::Saved, 0, 2);
cvar::CVar<bool> g_transparent_sort(
    "render.TransparentSort", false,
    "Orden entre familias de transparentes: vidrio, particulas, VFX y sprites ordenados juntos por distancia (el "
    "humo detras de una ventana ya no se pinta encima del vidrio; con camara ortografica, por profundidad). El agua "
    "va antes que todos",
    cvar::Saved);
cvar::CVar<bool> g_oit("render.Oit", false,
                       "Transparencia independiente del orden (weighted blended OIT) para las particulas y los VFX "
                       "de mezcla alfa: sin ordenar, sin parpadeos al cruzarse (no en el modo compatible)",
                       cvar::Saved);
}  // namespace

void syncTransparentSettings(gfx::VulkanRenderer& renderer) {
    renderer.setTransparentFogMode(std::clamp(g_fog_on_transparents.get(), 0, 2));
    renderer.setTransparentSort(g_transparent_sort.get());
    renderer.setOitEnabled(g_oit.get());
}

}  // namespace cramion::ecs
