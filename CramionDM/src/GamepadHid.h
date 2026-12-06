#pragma once

// Mandos HID genericos (Window.cpp, Windows): los que no son XInput ni
// DualShock 4 / DualSense (mandos USB baratos, 8BitDo en modo D, Logitech en
// modo D...). Lo que dice su descriptor (Layout: ejes por uso HID, botones y
// hat) pasa al mando estandar con un mapa: el de por defecto (la disposicion
// de DirectInput de Logitech, la mas comun) o uno del usuario en el formato
// de SDL (CRAMION_GAMEPAD_HID_MAP="a:b1,b:b2,x:b0,y:b3,..."; una linea de
// gamecontrollerdb.txt de Windows vale tal cual). Sin nada de Windows: lo
// prueba CramionInputTests.
//
// El mapa sigue el criterio de SDL: aN es el eje N en el orden de sortAxes,
// bN el boton N + 1, h0.M la cruceta (1 arriba, 2 derecha, 4 abajo, 8
// izquierda) y la Y de los sticks crece hacia abajo (read le da la vuelta:
// aqui la Y positiva es arriba, como XInput).

#include "GamepadCommon.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace cramion::dm::gamepad::hid {

// Paginas y usos HID que se leen.
inline constexpr std::uint16_t kPageDesktop = 0x01;
inline constexpr std::uint16_t kPageSimulation = 0x02;
inline constexpr std::uint16_t kPageButton = 0x09;
inline constexpr std::uint16_t kUsageX = 0x30;
inline constexpr std::uint16_t kUsageY = 0x31;
inline constexpr std::uint16_t kUsageZ = 0x32;
inline constexpr std::uint16_t kUsageRx = 0x33;
inline constexpr std::uint16_t kUsageRy = 0x34;
inline constexpr std::uint16_t kUsageRz = 0x35;
inline constexpr std::uint16_t kUsageWheel = 0x38;  // ultimo eje de Generic Desktop que se lee
inline constexpr std::uint16_t kUsageHat = 0x39;
inline constexpr std::uint16_t kUsageAccelerator = 0xC4;  // Simulation: gatillo derecho de algunos mandos
inline constexpr std::uint16_t kUsageBrake = 0xC5;        // Simulation: gatillo izquierdo
inline constexpr int kMaxButtons = 32;

// Un eje del descriptor (rango logico ya arreglado: fixRange).
struct AxisInfo {
    std::uint16_t page = kPageDesktop;
    std::uint16_t usage = 0;
    std::int32_t min = 0;
    std::int32_t max = 0;
};

// Lo que tiene el mando.
struct Layout {
    std::vector<AxisInfo> axes;  // en el orden de sortAxes (aN)
    int buttons = 0;             // bN = boton N + 1 de la pagina de botones
    bool hat = false;            // h0
    std::int32_t hat_min = 0;
    std::int32_t hat_max = 7;
};

// De donde sale un control del mando estandar.
struct Source {
    enum class Kind : std::uint8_t { None, Button, Axis, Hat };
    Kind kind = Kind::None;
    int index = 0;              // boton o eje
    std::uint8_t hat_mask = 0;  // h0.M
    bool invert = false;        // "a2~": el eje al reves
    int half = 0;               // "+a2" / "-a2": solo esa mitad (0..1)
};

struct Mapping {
    std::array<Source, kButtons> buttons{};
    std::array<Source, kAxes> axes{};
    bool any() const {
        for (const Source& s : buttons) {
            if (s.kind != Source::Kind::None) return true;
        }
        for (const Source& s : axes) {
            if (s.kind != Source::Kind::None) return true;
        }
        return false;
    }
};

// Un informe ya leido.
struct Report {
    std::vector<bool> buttons;         // pulsados (indice 0 = boton 1)
    std::vector<std::int32_t> values;  // uno por Layout::axes
    std::int32_t hat = -1;             // crudo; fuera de [hat_min, hat_max] = suelta
};

// Valor de `bits` bits con signo (HidP_GetUsageValue lo da sin extender).
inline std::int32_t signExtend(std::uint32_t raw, int bits) {
    if (bits <= 0 || bits >= 32) return static_cast<std::int32_t>(raw);
    const std::uint32_t sign = 1u << (bits - 1);
    raw &= (1u << bits) - 1u;
    return static_cast<std::int32_t>((raw ^ sign) - sign);
}

// Descriptores mal hechos: un maximo de 16 bits sin signo escrito como -1.
// true si el rango es de valores con signo (hay que extender).
inline bool fixRange(std::int32_t& min, std::int32_t& max, int bits) {
    if (max < min && min >= 0 && bits > 0 && bits < 32) max = static_cast<std::int32_t>((1u << bits) - 1u);
    return min < 0;
}

// Eje en [-1, 1] (el centro del rango es 0).
inline float normalizeAxis(std::int32_t value, std::int32_t min, std::int32_t max) {
    if (max <= min) return 0.0f;
    const double t = (static_cast<double>(value) - min) / (static_cast<double>(max) - min);
    return static_cast<float>(std::clamp(t * 2.0 - 1.0, -1.0, 1.0));
}

// Hat en bits de la cruceta (0 = suelta). 8 posiciones (0 arriba, en el
// sentido del reloj) o 4 (arriba, derecha, abajo, izquierda).
inline std::uint8_t hatMask(std::int32_t value, std::int32_t min, std::int32_t max) {
    const std::int32_t count = max - min + 1;
    if (value < min || value > max || (count != 8 && count != 4)) return 0;
    const int dir = static_cast<int>((value - min) * (8 / count));
    static constexpr std::uint8_t kMasks[8] = {1, 1 | 2, 2, 2 | 4, 4, 4 | 8, 8, 8 | 1};
    return kMasks[dir & 7];
}

// Orden de SDL: primero Generic Desktop por uso (X, Y, Z, Rx, Ry, Rz, Slider,
// Dial, Wheel), luego lo demas por pagina y uso.
inline void sortAxes(std::vector<AxisInfo>& axes) {
    std::stable_sort(axes.begin(), axes.end(), [](const AxisInfo& a, const AxisInfo& b) {
        const bool da = a.page == kPageDesktop;
        const bool db = b.page == kPageDesktop;
        if (da != db) return da;
        if (a.page != b.page) return a.page < b.page;
        return a.usage < b.usage;
    });
}

inline int axisIndex(const Layout& layout, std::uint16_t page, std::uint16_t usage) {
    for (std::size_t i = 0; i < layout.axes.size(); ++i) {
        if (layout.axes[i].page == page && layout.axes[i].usage == usage) return static_cast<int>(i);
    }
    return -1;
}

inline Source axisSource(int index, int half = 0) {
    Source s;
    s.kind = Source::Kind::Axis;
    s.index = index;
    s.half = half;
    return s;
}

inline Source buttonSource(int index) {
    Source s;
    s.kind = Source::Kind::Button;
    s.index = index;
    return s;
}

inline Source hatSource(std::uint8_t mask) {
    Source s;
    s.kind = Source::Kind::Hat;
    s.hat_mask = mask;
    return s;
}

inline void setButton(Mapping& m, GamepadButton b, const Source& s) { m.buttons[static_cast<std::size_t>(b)] = s; }
inline void setAxis(Mapping& m, GamepadAxis a, const Source& s) { m.axes[static_cast<std::size_t>(a)] = s; }

// El mapa por defecto (DirectInput, como un Logitech Dual Action / F310 en
// modo D): X/Y stick izquierdo; Z/Rz stick derecho (y Rx/Ry gatillos) o, si
// no hay Z y Rz, Rx/Ry stick derecho (y Z, los dos gatillos en un eje);
// Acelerador/Freno, gatillos. Botones: 1 X, 2 A, 3 B, 4 Y, 5 LB, 6 RB, 7 LT,
// 8 RT (si no hay gatillos analogicos), 9 Back, 10 Start, 11 L3, 12 R3.
inline Mapping defaultMapping(const Layout& layout) {
    Mapping m;
    const int x = axisIndex(layout, kPageDesktop, kUsageX);
    const int y = axisIndex(layout, kPageDesktop, kUsageY);
    const int z = axisIndex(layout, kPageDesktop, kUsageZ);
    const int rx = axisIndex(layout, kPageDesktop, kUsageRx);
    const int ry = axisIndex(layout, kPageDesktop, kUsageRy);
    const int rz = axisIndex(layout, kPageDesktop, kUsageRz);
    const int accelerator = axisIndex(layout, kPageSimulation, kUsageAccelerator);
    const int brake = axisIndex(layout, kPageSimulation, kUsageBrake);
    if (x >= 0) setAxis(m, GamepadAxis::LeftX, axisSource(x));
    if (y >= 0) setAxis(m, GamepadAxis::LeftY, axisSource(y));
    bool analog_triggers = false;
    if (z >= 0 && rz >= 0) {
        setAxis(m, GamepadAxis::RightX, axisSource(z));
        setAxis(m, GamepadAxis::RightY, axisSource(rz));
        if (rx >= 0 && ry >= 0) {
            setAxis(m, GamepadAxis::LeftTrigger, axisSource(rx));
            setAxis(m, GamepadAxis::RightTrigger, axisSource(ry));
            analog_triggers = true;
        }
    } else if (rx >= 0 && ry >= 0) {
        setAxis(m, GamepadAxis::RightX, axisSource(rx));
        setAxis(m, GamepadAxis::RightY, axisSource(ry));
        if (z >= 0) {
            setAxis(m, GamepadAxis::LeftTrigger, axisSource(z, +1));
            setAxis(m, GamepadAxis::RightTrigger, axisSource(z, -1));
            analog_triggers = true;
        }
    }
    if (accelerator >= 0 && brake >= 0) {
        setAxis(m, GamepadAxis::LeftTrigger, axisSource(brake));
        setAxis(m, GamepadAxis::RightTrigger, axisSource(accelerator));
        analog_triggers = true;
    }
    static constexpr GamepadButton kOrder[] = {GamepadButton::X,           GamepadButton::A,
                                               GamepadButton::B,           GamepadButton::Y,
                                               GamepadButton::LeftShoulder, GamepadButton::RightShoulder};
    for (int i = 0; i < 6 && i < layout.buttons; ++i) setButton(m, kOrder[i], buttonSource(i));
    if (!analog_triggers && layout.buttons > 7) {
        setAxis(m, GamepadAxis::LeftTrigger, buttonSource(6));
        setAxis(m, GamepadAxis::RightTrigger, buttonSource(7));
    }
    if (layout.buttons > 8) setButton(m, GamepadButton::Back, buttonSource(8));
    if (layout.buttons > 9) setButton(m, GamepadButton::Start, buttonSource(9));
    if (layout.buttons > 10) setButton(m, GamepadButton::LeftStick, buttonSource(10));
    if (layout.buttons > 11) setButton(m, GamepadButton::RightStick, buttonSource(11));
    if (layout.hat) {
        setButton(m, GamepadButton::DpadUp, hatSource(1));
        setButton(m, GamepadButton::DpadRight, hatSource(2));
        setButton(m, GamepadButton::DpadDown, hatSource(4));
        setButton(m, GamepadButton::DpadLeft, hatSource(8));
    }
    return m;
}

// "b3", "a2", "+a2", "-a2", "a2~", "h0.4". false si no se entiende.
inline bool parseSource(std::string_view text, Source& out) {
    out = Source{};
    if (text.empty()) return false;
    if (text.front() == '+' || text.front() == '-') {
        out.half = text.front() == '+' ? 1 : -1;
        text.remove_prefix(1);
    }
    if (!text.empty() && text.back() == '~') {
        out.invert = true;
        text.remove_suffix(1);
    }
    if (text.size() < 2) return false;
    const char kind = text.front();
    text.remove_prefix(1);
    const std::string digits(text);
    char* end = nullptr;
    const long index = std::strtol(digits.c_str(), &end, 10);
    if (end == digits.c_str() || index < 0) return false;
    if (kind == 'b' && *end == '\0' && out.half == 0 && !out.invert) {
        out.kind = Source::Kind::Button;
        out.index = static_cast<int>(index);
        return index < kMaxButtons;
    }
    if (kind == 'a' && *end == '\0') {
        out.kind = Source::Kind::Axis;
        out.index = static_cast<int>(index);
        return true;
    }
    if (kind == 'h' && index == 0 && *end == '.' && out.half == 0 && !out.invert) {
        const long mask = std::strtol(end + 1, &end, 10);
        if (*end != '\0' || mask <= 0 || mask > 15) return false;
        out.kind = Source::Kind::Hat;
        out.hat_mask = static_cast<std::uint8_t>(mask);
        return true;
    }
    return false;
}

// Una linea de SDL ("guid,nombre,a:b1,...,platform:Windows" o solo los
// pares). Lo que no se conoce (guide, misc1, paddles, touchpad) se ignora.
// false si no queda ningun control.
inline bool parseMapping(std::string_view text, Mapping& out) {
    struct Name {
        const char* name;
        bool axis;
        int target;
    };
    static constexpr Name kNames[] = {
        {"a", false, static_cast<int>(GamepadButton::A)},
        {"b", false, static_cast<int>(GamepadButton::B)},
        {"x", false, static_cast<int>(GamepadButton::X)},
        {"y", false, static_cast<int>(GamepadButton::Y)},
        {"leftshoulder", false, static_cast<int>(GamepadButton::LeftShoulder)},
        {"rightshoulder", false, static_cast<int>(GamepadButton::RightShoulder)},
        {"leftstick", false, static_cast<int>(GamepadButton::LeftStick)},
        {"rightstick", false, static_cast<int>(GamepadButton::RightStick)},
        {"start", false, static_cast<int>(GamepadButton::Start)},
        {"back", false, static_cast<int>(GamepadButton::Back)},
        {"dpup", false, static_cast<int>(GamepadButton::DpadUp)},
        {"dpdown", false, static_cast<int>(GamepadButton::DpadDown)},
        {"dpleft", false, static_cast<int>(GamepadButton::DpadLeft)},
        {"dpright", false, static_cast<int>(GamepadButton::DpadRight)},
        {"leftx", true, static_cast<int>(GamepadAxis::LeftX)},
        {"lefty", true, static_cast<int>(GamepadAxis::LeftY)},
        {"rightx", true, static_cast<int>(GamepadAxis::RightX)},
        {"righty", true, static_cast<int>(GamepadAxis::RightY)},
        {"lefttrigger", true, static_cast<int>(GamepadAxis::LeftTrigger)},
        {"righttrigger", true, static_cast<int>(GamepadAxis::RightTrigger)},
    };
    out = Mapping{};
    while (!text.empty()) {
        const std::size_t comma = text.find(',');
        std::string_view field = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!field.empty() && (field.front() == ' ' || field.front() == '\t')) field.remove_prefix(1);
        while (!field.empty() && (field.back() == ' ' || field.back() == '\t' || field.back() == '\r')) field.remove_suffix(1);
        const std::size_t colon = field.find(':');
        if (colon == std::string_view::npos) continue;  // guid y nombre
        const std::string_view name = field.substr(0, colon);
        Source source;
        if (!parseSource(field.substr(colon + 1), source)) continue;
        for (const Name& n : kNames) {
            if (name != n.name) continue;
            if (n.axis) {
                out.axes[static_cast<std::size_t>(n.target)] = source;
            } else {
                out.buttons[static_cast<std::size_t>(n.target)] = source;
            }
            break;
        }
    }
    return out.any();
}

// Valor de una fuente: sticks en [-1, 1] (criterio de SDL: Y hacia abajo),
// gatillos y botones en [0, 1].
inline float sourceValue(const Layout& layout, const Report& report, const Source& s, bool trigger) {
    switch (s.kind) {
        case Source::Kind::Button:
            return s.index >= 0 && static_cast<std::size_t>(s.index) < report.buttons.size() &&
                           report.buttons[static_cast<std::size_t>(s.index)]
                       ? 1.0f
                       : 0.0f;
        case Source::Kind::Hat:
            return layout.hat && (hatMask(report.hat, layout.hat_min, layout.hat_max) & s.hat_mask) != 0 ? 1.0f : 0.0f;
        case Source::Kind::Axis: {
            if (s.index < 0 || static_cast<std::size_t>(s.index) >= layout.axes.size() ||
                static_cast<std::size_t>(s.index) >= report.values.size()) {
                return 0.0f;
            }
            const AxisInfo& info = layout.axes[static_cast<std::size_t>(s.index)];
            float v = normalizeAxis(report.values[static_cast<std::size_t>(s.index)], info.min, info.max);
            if (s.invert) v = -v;
            if (s.half > 0) return std::max(v, 0.0f);
            if (s.half < 0) return std::max(-v, 0.0f);
            // Un eje entero a un gatillo: de [-1, 1] a [0, 1] (en reposo, al minimo).
            return trigger ? (v + 1.0f) * 0.5f : v;
        }
        case Source::Kind::None: break;
    }
    return 0.0f;
}

// El estado del mando estandar con ese mapa (Y de los sticks hacia arriba).
inline State read(const Layout& layout, const Mapping& mapping, const Report& report) {
    State out;
    for (std::size_t b = 0; b < kButtons; ++b) {
        out.buttons[b] = sourceValue(layout, report, mapping.buttons[b], true) > 0.5f;
    }
    for (std::size_t a = 0; a < kAxes; ++a) {
        const GamepadAxis axis = static_cast<GamepadAxis>(a);
        const bool trigger = axis == GamepadAxis::LeftTrigger || axis == GamepadAxis::RightTrigger;
        float v = sourceValue(layout, report, mapping.axes[a], trigger);
        if (axis == GamepadAxis::LeftY || axis == GamepadAxis::RightY) v = -v;
        out.axes[a] = v;
    }
    return out;
}

}  // namespace cramion::dm::gamepad::hid
