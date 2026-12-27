#ifndef CRAMION_CORE_RENDER_PIPELINE_SETTINGS_H
#define CRAMION_CORE_RENDER_PIPELINE_SETTINGS_H

// Con que pipeline se dibuja y los mandos del PSX (gfx::RenderPipeline,
// gfx::PsxSettings) como ajustes: las CVars render.Pipeline y render.psx.*, que
// RenderSync pasa al renderizador cada frame.
//
// Por aqui pasan todos los que lo cambian: la consola, Graphics de los scripts,
// Graphics.ini, el editor y el MCP. Lo cambia uno y lo ven los demas, en el
// frame siguiente y sin recargar nada.

#include "CramionCore/cvar/CVar.h"

#include <CramionFX/vk/RenderPipeline.h>

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace cramion::ecs {

gfx::RenderPipeline renderPipeline();
void setRenderPipeline(gfx::RenderPipeline pipeline);

gfx::PsxSettings psxSettings();
void setPsxSettings(const gfx::PsxSettings& settings);

// Un mando del PSX. El tipo, los limites y la explicacion son los de su CVar.
struct PsxKnob {
    const char* key;         // en Graphics.ini, Graphics::set y el MCP: "psx_lines"
    cvar::CVarBase* value;   // render.psx.Lines
    const char* group;       // en el editor: los de un grupo van seguidos en la tabla
    const char* label;
    const char* format;      // como se ensena el numero ("%.0f m"); nullptr = no es un numero
    const char* zero = nullptr;  // que se ensena con un 0, si no es un numero mas ("Todos")
    bool color = false;      // texto "#RRGGBB"
};
std::span<const PsxKnob> psxKnobs();
const PsxKnob* findPsxKnob(std::string_view key);

// "#RRGGBB" <-> rojo, verde y azul en sRGB (0..1). false si no es un color.
bool parseHexColor(std::string_view text, float (&color)[3]);
std::string hexColor(const float (&color)[3]);

}  // namespace cramion::ecs

#endif  // CRAMION_CORE_RENDER_PIPELINE_SETTINGS_H
