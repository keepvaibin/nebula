// 2484: the right quarter grey by the distance from the eye, the rest as the passes before left it.
float4 post(PostIn i) {
    return i.uv.x > 0.75 ? float4(saturate(depth(i.uv) / 20000.0).xxx, 1.0) : scene(i.uv);
}
