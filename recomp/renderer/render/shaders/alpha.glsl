// How much of a flat picture is there, by its alpha times its colour's. Light that is added may count almost twice: the cores of sparks and
// explosions. cut above 0: it is there whole where the alpha is more than that, elsewhere not at all, with an edge a pixel wide. change: of
// the alpha from pixel to pixel.
float with_edge(float alpha, float covers, float cut, float change)
{
    if (cut > 0.0) return clamp((alpha - cut) / max(change, 1.0 / 1024.0) + 0.5, 0.0, 1.0);
    return min(alpha, covers > 0.0 ? 1.0 : 2.0);
}
