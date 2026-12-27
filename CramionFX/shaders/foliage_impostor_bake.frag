#version 450
#extension GL_GOOGLE_include_directive : require
#ifndef CRAMION_COMPAT
#extension GL_EXT_demote_to_helper_invocation : require
#endif

// Horneado de un impostor: el sombreado de siempre de los arboles, a un atlas.
#define FOLIAGE_BAKE 1
#include "foliage_fragment.glsl"
