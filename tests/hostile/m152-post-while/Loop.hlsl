float4 post(PostIn i)
{
    float4 s = 0;
    while (true) { s += scene(i.uv); }
    return s;
}
