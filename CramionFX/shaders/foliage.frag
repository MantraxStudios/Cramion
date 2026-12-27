#version 450
#extension GL_GOOGLE_include_directive : require
#ifndef CRAMION_COMPAT
#extension GL_EXT_demote_to_helper_invocation : require
#endif

// Los arboles en el G-buffer: el sombreado esta en foliage_fragment.glsl, que
// tambien usa foliage_impostor_bake.frag para hornear los de lejos.
#include "foliage_fragment.glsl"
