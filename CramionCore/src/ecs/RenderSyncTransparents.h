#ifndef CRAMION_ECS_RENDER_SYNC_TRANSPARENTS_H
#define CRAMION_ECS_RENDER_SYNC_TRANSPARENTS_H

namespace cramion::gfx {
class VulkanRenderer;
}

namespace cramion::ecs {

// Cramion 3.0 (v3-transparentes): las CVars de lo transparente
// (render.FogOnTransparents, render.TransparentSort, render.Oit) al
// renderizador. Cada frame, desde RenderSync (RenderSyncTransparents.cpp).
void syncTransparentSettings(gfx::VulkanRenderer& renderer);

}  // namespace cramion::ecs

#endif  // CRAMION_ECS_RENDER_SYNC_TRANSPARENTS_H
