// Fills every fragment with one color from fragment uniform buffer 0.
cbuffer SolidColor : register(b0, space3) {
    float4 color;
};

float4 main() : SV_Target0 {
    return color;
}
