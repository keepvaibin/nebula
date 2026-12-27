// 2484: the top half is picture 0 (black when the slot is empty), the bottom as the passes before left it.
float4 post(PostIn i) {
    if (i.uv.y >= 0.5) return scene(i.uv);
    if (post_image_size(0).x != 2.0) return float4(0.0, 0.0, 0.0, 1.0);
    return float4(post_image(0, i.uv).rgb, 1.0);
}
