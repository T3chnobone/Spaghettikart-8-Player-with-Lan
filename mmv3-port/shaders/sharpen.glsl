// Contrast-adaptive sharpening (after AMD FidelityFX CAS, simplified).
// Useful after upscaling (render_scale < 1) or together with fxaa.
const float SHARPNESS = 0.6;   // 0 = off .. 1 = strong

void main() {
    vec2 px = 1.0 / SourceSize;
    vec3 a = texture(Source, vTexCoord + vec2(0.0, -px.y)).rgb;
    vec3 b = texture(Source, vTexCoord + vec2(-px.x, 0.0)).rgb;
    vec3 c = texture(Source, vTexCoord).rgb;
    vec3 d = texture(Source, vTexCoord + vec2(px.x, 0.0)).rgb;
    vec3 e = texture(Source, vTexCoord + vec2(0.0, px.y)).rgb;
    vec3 mn = min(min(min(a, b), min(d, e)), c);
    vec3 mx = max(max(max(a, b), max(d, e)), c);
    vec3 amp = clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0);
    amp = sqrt(amp);
    float peak = -1.0 / mix(8.0, 5.0, SHARPNESS);
    vec3 w = amp * peak;
    vec3 rcp = 1.0 / (1.0 + 4.0 * w);
    FragColor = vec4(clamp((c + (a + b + d + e) * w) * rcp, 0.0, 1.0), 1.0);
}
