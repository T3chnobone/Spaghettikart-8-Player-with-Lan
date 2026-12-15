// Mild colour grading: saturation and gamma lift for the dark 1998 palette.
const float SATURATION = 1.15;
const float GAMMA = 0.95;
const float BRIGHTNESS = 1.03;

void main() {
    vec3 c = texture(Source, vTexCoord).rgb;
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    c = mix(vec3(l), c, SATURATION);
    c = pow(max(c, 0.0), vec3(GAMMA)) * BRIGHTNESS;
    FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
