float4 post(PostIn i)
{
    float4 s = 0;
    for (int k = 0; k < 100000; k++) s += scene(i.uv + k * 0.0001);
    return s;
}
