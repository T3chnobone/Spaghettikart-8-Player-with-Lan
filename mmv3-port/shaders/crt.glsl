// Simple CRT look: scanlines at the game's original 480-line resolution, an aperture-grille
// mask at output resolution, slight bloom and vignette. Best used alone (shaders=crt).
const float SCANLINES = 240.0;    // 240 = one line per original 320x240 row, 480 = finer
const float SCAN_STRENGTH = 0.35;
const float MASK_STRENGTH = 0.15;
const float CURVATURE = 0.03;

vec2 Warp(vec2 uv) {
    vec2 c = uv * 2.0 - 1.0;
    c *= 1.0 + CURVATURE * dot(c, c);
    return c * 0.5 + 0.5;
}

void main() {
    vec2 uv = Warp(vTexCoord);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) { FragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
    vec3 col = texture(Source, uv).rgb;
    vec3 glow = (texture(Source, uv + vec2(1.5, 0.0) / SourceSize).rgb +
                 texture(Source, uv - vec2(1.5, 0.0) / SourceSize).rgb) * 0.5;
    col = mix(col, max(col, glow), 0.3);
    float line = 0.5 + 0.5 * cos(uv.y * SCANLINES * 6.2831853);
    col *= 1.0 - SCAN_STRENGTH * line * (1.0 - dot(col, vec3(0.33)) * 0.6);
    int m = int(mod(gl_FragCoord.x, 3.0));
    vec3 mask = m == 0 ? vec3(1.0, 1.0 - MASK_STRENGTH, 1.0 - MASK_STRENGTH)
              : m == 1 ? vec3(1.0 - MASK_STRENGTH, 1.0, 1.0 - MASK_STRENGTH)
                       : vec3(1.0 - MASK_STRENGTH, 1.0 - MASK_STRENGTH, 1.0);
    col *= mask * (1.0 + MASK_STRENGTH * 0.8);
    vec2 v = uv * (1.0 - uv);
    col *= pow(clamp(v.x * v.y * 16.0, 0.0, 1.0), 0.15);
    FragColor = vec4(col, 1.0);
}
