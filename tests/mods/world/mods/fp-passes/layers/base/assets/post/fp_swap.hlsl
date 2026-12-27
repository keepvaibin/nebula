// 2484: the right half with red and green swapped, the left as the pass before left it.
float4 post(PostIn i) {
    float4 c = scene(i.uv);
    return i.uv.x < 0.5 ? c : float4(c.g, c.r, c.b, 1.0);
}
