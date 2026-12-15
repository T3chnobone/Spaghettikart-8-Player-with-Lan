// Light horizontal scanlines without curvature or mask; works with any resolution.
const float LINES = 480.0;
const float STRENGTH = 0.25;

void main() {
    vec3 col = texture(Source, vTexCoord).rgb;
    float s = 0.5 + 0.5 * cos(vTexCoord.y * LINES * 6.2831853);
    FragColor = vec4(col * (1.0 - STRENGTH * s), 1.0);
}
