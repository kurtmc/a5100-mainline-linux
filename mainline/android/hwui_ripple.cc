// The ripple under a finger, without the glitter.
//
// RippleShader.java gives its program as text to every ripple that begins, and Skia translates it each time, on the thread that also has to react to the finger. That was 3 million instructions
// for each touch, and 5 million more for the first one in a program. The graphics chip then computed noise and three grids of circles for each point of the row.
// Here the same circle grows and fades with the same numbers, but without the glittering ring. It is translated once, before the programs are born from zygote.
// debug.hwui.a5100_ripple=0 brings the glitter back, for programs that start then.
#include <jni.h>
#include <string.h>
#include "SkRuntimeEffect.h"

// The names that RippleShader.java and AnimatedDrawables.h give values to all have to be there.
static const char PLAIN[] = R"(
uniform vec2 in_origin, in_touch;
uniform float in_progress, in_maxRadius;
uniform vec2 in_resolutionScale, in_noiseScale;
uniform float in_hasMask, in_noisePhase, in_turbulencePhase;
uniform vec2 in_tCircle1, in_tCircle2, in_tCircle3, in_tRotation1, in_tRotation2, in_tRotation3;
layout(color) uniform vec4 in_color, in_sparkleColor;
uniform shader in_shader;
vec4 main(vec2 p) {
    float fade = min(saturate(in_progress / .13), saturate((1. - in_progress) / .6));
    vec2 center = mix(in_touch, in_origin, saturate(in_progress * 2.));
    float a = (1. - smoothstep(.5, 1.5, distance(p, center) / (in_maxRadius * in_progress))) * fade * in_color.a;
    if (in_hasMask == 1.) a *= in_shader.eval(p).a > 0. ? 1. : 0.;
    return vec4(in_color.rgb * a, a);
})";

extern "C" int __system_property_get(const char* key, char* value);

#pragma clang diagnostic ignored "-Wreturn-type-c-linkage"
extern "C" SkRuntimeEffect::Result calls___ZN15SkRuntimeEffect13MakeForShaderE8SkStringRKNS_7OptionsE(SkString text, const SkRuntimeEffect::Options& options) {
    static SkRuntimeEffect* ripple;
    char wanted[92] = "";
    if (!strstr(text.c_str(), "in_sparkleColor") || !strstr(text.c_str(), "in_tRotation3") || (__system_property_get("debug.hwui.a5100_ripple", wanted) > 0 && wanted[0] == '0'))
        return SkRuntimeEffect::MakeForShader(std::move(text), options);
    if (SkRuntimeEffect* known = __atomic_load_n(&ripple, __ATOMIC_ACQUIRE)) return {sk_ref_sp(known), SkString("")};
    SkRuntimeEffect::Result made = SkRuntimeEffect::MakeForShader(SkString(PLAIN), options);
    SkRuntimeEffect* none = nullptr;
    if (made.effect && __atomic_compare_exchange_n(&ripple, &none, made.effect.get(), false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) made.effect->ref();  // it stays for good
    return made;
}

// Called once in zygote, when the functions of Shader.java become known
int register_android_graphics_Shader(JNIEnv*);
extern "C" int virtual___Z32register_android_graphics_ShaderP7_JNIEnv(JNIEnv* env) {
    calls___ZN15SkRuntimeEffect13MakeForShaderE8SkStringRKNS_7OptionsE(SkString(PLAIN), SkRuntimeEffect::Options());
    return register_android_graphics_Shader(env);
}
