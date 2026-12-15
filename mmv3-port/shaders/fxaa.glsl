// FXAA 3.11-style edge anti-aliasing (quality preset close to "console" FXAA).
// Smooths polygon edges of the upscaled 1998 geometry without blurring textures much.
float Luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

void main() {
    vec2 px = 1.0 / SourceSize;
    vec3 rgbM  = texture(Source, vTexCoord).rgb;
    vec3 rgbNW = texture(Source, vTexCoord + vec2(-1.0, -1.0) * px).rgb;
    vec3 rgbNE = texture(Source, vTexCoord + vec2( 1.0, -1.0) * px).rgb;
    vec3 rgbSW = texture(Source, vTexCoord + vec2(-1.0,  1.0) * px).rgb;
    vec3 rgbSE = texture(Source, vTexCoord + vec2( 1.0,  1.0) * px).rgb;
    float lM = Luma(rgbM), lNW = Luma(rgbNW), lNE = Luma(rgbNE), lSW = Luma(rgbSW), lSE = Luma(rgbSE);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    if (lMax - lMin < max(0.0312, lMax * 0.125)) { FragColor = vec4(rgbM, 1.0); return; }

    vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), ((lNW + lSW) - (lNE + lSE)));
    float reduce = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0);
    float rcpMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcpMin, vec2(-8.0), vec2(8.0)) * px;

    vec3 a = 0.5 * (texture(Source, vTexCoord + dir * (1.0 / 3.0 - 0.5)).rgb +
                    texture(Source, vTexCoord + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 b = a * 0.5 + 0.25 * (texture(Source, vTexCoord + dir * -0.5).rgb +
                               texture(Source, vTexCoord + dir * 0.5).rgb);
    float lB = Luma(b);
    FragColor = vec4((lB < lMin || lB > lMax) ? a : b, 1.0);
}
