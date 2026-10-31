// The fragment shader of a mesh draw: the vertex color times the draw's color, discarded below the material's alpha
// cutoff. Fragment uniform buffer 0 holds both.
cbuffer Draw : register(b0, space3) {
    float4 color;
    float alpha_cutoff; // 0: keeps every fragment
};

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
};

float4 main(Input input) : SV_Target0 {
    const float4 result = input.color * color;
    if (result.a < alpha_cutoff)
        discard;
    return result;
}
