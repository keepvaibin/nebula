// A 2.0.0 program: these three names are its own.
float4 post_image(uint slot, float2 uv) {
    return float4(1.0, 0.0, 1.0, 1.0);
}
float2 post_image_size(uint slot) {
    return float2(8.0, 8.0);
}
float4 post_image_texel(uint slot, int2 texel) {
    return float4(0.0, 1.0, 0.0, 1.0);
}
float4 post(PostIn i) {
    if (i.uv.x < 0.5) {
        return post_image(0, i.uv);
    }
    return post_image_texel(1, int2(post_image_size(0)));
}
