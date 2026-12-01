// The particle shapes (R4.4, particle_shapes.hlsl) against the old eye-space matrices (ParticleDraw.cpp's billboards,
// Y-billboards, D-billboards and world shapes, taken back to the world through the camera's inverse): for random cameras,
// places, sizes and turns, every corner of the material's quad lands where the old matrix put it, within the renderers'
// tolerance. The new arithmetic is the program's, in its order: the place plus the view's axes times the old eye-space
// matrix's corner. A planted fault (the view's rotation used as it is, not turned back) is refused. The stripe's two
// triangles between neighbours are the old strip's, winding kept.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>

namespace {
    typedef float Mtx[3][4];

    struct V3 {
        float x, y, z;
    };

    V3 sub(V3 a, V3 b) {
        return {a.x - b.x, a.y - b.y, a.z - b.z};
    }
    V3 cross(V3 a, V3 b) {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
    float dot(V3 a, V3 b) {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }
    V3 normalize(V3 a) {
        const float l = std::sqrt(dot(a, a));
        return {a.x / l, a.y / l, a.z / l};
    }
    bool nearZero(V3 v) {
        return std::fabs(v.x) <= 0.001f && std::fabs(v.y) <= 0.001f && std::fabs(v.z) <= 0.001f;
    }

    // A camera looking from `eye` at `at`, up near y: rows right, up, back; the translation takes the eye to 0.
    void lookAt(V3 eye, V3 at, Mtx out) {
        const V3 back = normalize(sub(eye, at));
        const V3 right = normalize(cross({0.0f, 1.0f, 0.0f}, back));
        const V3 up = cross(back, right);
        const V3 rows[3] = {right, up, back};
        for (int r = 0; r < 3; r++) {
            out[r][0] = rows[r].x;
            out[r][1] = rows[r].y;
            out[r][2] = rows[r].z;
            out[r][3] = -dot(rows[r], eye);
        }
    }

    void concat(const Mtx a, const Mtx b, Mtx out) {
        Mtx t;
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 4; c++) {
                t[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c] + (c == 3 ? a[r][3] : 0.0f);
            }
        }
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 4; c++) {
                out[r][c] = t[r][c];
            }
        }
    }

    // The general inverse of a 3x4 matrix (NebulaMtxInverse's: the 3x3 by cofactors, the translation through it).
    void inverse(const Mtx m, Mtx out) {
        const float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                          m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        const float k = 1.0f / det;
        out[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * k;
        out[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k;
        out[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k;
        out[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * k;
        out[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k;
        out[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k;
        out[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * k;
        out[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k;
        out[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k;
        for (int r = 0; r < 3; r++) {
            out[r][3] = -(out[r][0] * m[0][3] + out[r][1] * m[1][3] + out[r][2] * m[2][3]);
        }
    }

    V3 times(const Mtx m, V3 p) {
        return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3], m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
                m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
    }

    // particle_quads.hlsli's quad_place: three planes of nine 50-unit quads.
    V3 quadPlace(uint32_t i) {
        const uint32_t plane = i / 36u < 2u ? i / 36u : 2u;
        const uint32_t k = (i % 36u) / 4u;
        const uint32_t c = i & 3u;
        const float u = -25.0f * float(k % 3u) + ((c == 1u || c == 2u) ? 50.0f : 0.0f);
        const float v = 25.0f * float(k / 3u) - (c >= 2u ? 50.0f : 0.0f);
        return plane == 0u ? V3{u, v, 0.0f} : (plane == 1u ? V3{u, 0.0f, -v} : V3{0.0f, v, u});
    }

    enum Kind { Billboard, YBillboard, DBillboard, World };

    struct Particle {
        Kind kind;
        V3 pos;
        float sx, sy, sn, cs;
        V3 way;     // a D-billboard's
        Mtx world;  // a world shape's (columns scaled, the place in the last)
    };

    // The old draw: the eye-space matrix ParticleDraw.cpp built, through the camera's inverse; false where it drew none.
    bool oldCorner(const Particle& rP, const Mtx view, V3 p, V3& rOut) {
        Mtx eye = {};
        const V3 at = times(view, rP.pos);
        if (rP.kind == World) {
            concat(view, rP.world, eye);
        } else if (rP.kind == Billboard) {
            eye[0][0] = rP.cs * rP.sx;
            eye[0][1] = -rP.sn * rP.sy;
            eye[1][0] = rP.sn * rP.sx;
            eye[1][1] = rP.cs * rP.sy;
            eye[2][2] = 1.0f;
        } else if (rP.kind == YBillboard) {
            V3 axis = {0.0f, view[1][1], view[2][1]};
            if (nearZero(axis)) {
                return false;
            }
            axis = normalize(axis);
            const float sinX = rP.sn * rP.sx;
            const float cosY = rP.cs * rP.sy;
            eye[0][0] = rP.cs * rP.sx;
            eye[0][1] = -rP.sn * rP.sy;
            eye[1][0] = sinX * axis.y;
            eye[1][1] = cosY * axis.y;
            eye[1][2] = -axis.z;
            eye[2][0] = sinX * axis.z;
            eye[2][1] = cosY * axis.z;
            eye[2][2] = axis.y;
        } else {
            V3 d = cross(rP.way, {view[2][0], view[2][1], view[2][2]});
            if (nearZero(d)) {
                return false;
            }
            d = normalize(d);
            const V3 de = {view[0][0] * d.x + view[0][1] * d.y + view[0][2] * d.z, view[1][0] * d.x + view[1][1] * d.y + view[1][2] * d.z,
                           view[2][0] * d.x + view[2][1] * d.y + view[2][2] * d.z};
            eye[0][0] = de.x * rP.sx;
            eye[0][1] = -de.y * rP.sy;
            eye[1][0] = de.y * rP.sx;
            eye[1][1] = de.x * rP.sy;
            eye[2][2] = 1.0f;
        }
        if (rP.kind != World) {
            eye[0][3] = at.x;
            eye[1][3] = at.y;
            eye[2][3] = at.z;
        }
        Mtx back;
        Mtx world;
        inverse(view, back);
        concat(back, eye, world);
        rOut = times(world, p);
        return true;
    }

    // particle_shapes.hlsl's corner: `planted` uses the view's rotation unturned.
    bool newCorner(const Particle& rP, const Mtx view, V3 p, V3& rOut, bool planted) {
        const V3 vx = {view[0][0], view[0][1], view[0][2]};
        const V3 vy = {view[1][0], view[1][1], view[1][2]};
        const V3 vz = {view[2][0], view[2][1], view[2][2]};
        if (rP.kind == World) {
            const V3 a = {rP.world[0][0], rP.world[1][0], rP.world[2][0]};
            const V3 b = {rP.world[0][1], rP.world[1][1], rP.world[2][1]};
            const V3 c = {rP.world[0][2], rP.world[1][2], rP.world[2][2]};
            V3 w = {a.x * p.x, a.y * p.x, a.z * p.x};
            w = {w.x + b.x * p.y, w.y + b.y * p.y, w.z + b.z * p.y};
            w = {w.x + c.x * p.z, w.y + c.y * p.z, w.z + c.z * p.z};
            rOut = {rP.pos.x + w.x, rP.pos.y + w.y, rP.pos.z + w.z};
            return true;
        }
        V3 e0 = {0, 0, 0};
        V3 e1 = {0, 0, 0};
        V3 e2 = {0, 0, 1};
        if (rP.kind == DBillboard) {
            V3 d = cross(rP.way, vz);
            if (nearZero(d)) {
                return false;
            }
            d = normalize(d);
            const float dx = dot(vx, d);
            const float dy = dot(vy, d);
            e0 = {dx * rP.sx, -dy * rP.sy, 0};
            e1 = {dy * rP.sx, dx * rP.sy, 0};
        } else {
            e0 = {rP.cs * rP.sx, -rP.sn * rP.sy, 0};
            e1 = {rP.sn * rP.sx, rP.cs * rP.sy, 0};
            if (rP.kind == YBillboard) {
                float y = vy.y;
                float z = vz.y;
                if (nearZero({0.0f, y, z})) {
                    return false;
                }
                const float l = std::sqrt(y * y + z * z);
                y /= l;
                z /= l;
                e2 = {e1.x * z, e1.y * z, y};
                e1 = {e1.x * y, e1.y * y, -z};
            }
        }
        const V3 eye = {dot(e0, p), dot(e1, p), dot(e2, p)};
        V3 w;
        if (!planted) {
            w = {vx.x * eye.x, vx.y * eye.x, vx.z * eye.x};
            w = {w.x + vy.x * eye.y, w.y + vy.y * eye.y, w.z + vy.z * eye.y};
            w = {w.x + vz.x * eye.z, w.y + vz.y * eye.z, w.z + vz.z * eye.z};
        } else {
            w = {dot(vx, eye), dot(vy, eye), dot(vz, eye)};
        }
        rOut = {rP.pos.x + w.x, rP.pos.y + w.y, rP.pos.z + w.z};
        return true;
    }

    // The stripe: its corners in the strip's order (c0, c1 of particle i, then i + 1); the old strip's two triangles
    // (IndexPatterns' strip: the odd one turned) and particle_shapes.hlsl's six vertices.
    bool stripeTrianglesMatch() {
        const uint32_t strip[2][3] = {{0, 1, 2}, {2, 1, 3}};
        uint32_t mine[2][3];
        for (uint32_t v = 0; v < 6; v++) {
            const bool next = v == 2u || v == 4u || v == 5u;
            const bool second = v == 1u || v == 3u || v == 4u;
            mine[v / 3][v % 3] = (next ? 2u : 0u) + (second ? 1u : 0u);
        }
        for (int t = 0; t < 2; t++) {
            bool rotated = false;
            for (int r = 0; r < 3; r++) {
                rotated = rotated || (mine[t][0] == strip[t][r] && mine[t][1] == strip[t][(r + 1) % 3] && mine[t][2] == strip[t][(r + 2) % 3]);
            }
            if (!rotated) {
                return false;
            }
        }
        return true;
    }
    // The generator's state is kilobytes: kept off the stack (the frame limit).
    std::mt19937 sRandom(20261201u);
}  // namespace

int main() {
    std::uniform_real_distribution< float > place(-8000.0f, 8000.0f);
    std::uniform_real_distribution< float > unit(-1.0f, 1.0f);
    std::uniform_real_distribution< float > size(0.05f, 6.0f);
    int failures = 0;
    int plantedCaught = 0;
    int compared = 0;
    for (int n = 0; n < 40000; n++) {
        Mtx view;
        lookAt({place(sRandom), place(sRandom), place(sRandom)}, {place(sRandom), place(sRandom), place(sRandom)}, view);
        Particle p;
        p.kind = static_cast< Kind >(n % 4);
        p.pos = {place(sRandom), place(sRandom), place(sRandom)};
        p.sx = size(sRandom);
        p.sy = size(sRandom);
        const float angle = unit(sRandom) * 3.14159265f;
        p.sn = std::sin(angle);
        p.cs = std::cos(angle);
        p.way = {unit(sRandom), unit(sRandom), unit(sRandom)};
        // A world shape: a turn about a random axis, scaled per column, at the place.
        const V3 axis = normalize({unit(sRandom), unit(sRandom), unit(sRandom)});
        const float s = std::sin(angle);
        const float c = std::cos(angle);
        const float t = 1.0f - c;
        const float rot[3][3] = {{t * axis.x * axis.x + c, t * axis.x * axis.y - s * axis.z, t * axis.x * axis.z + s * axis.y},
                                 {t * axis.x * axis.y + s * axis.z, t * axis.y * axis.y + c, t * axis.y * axis.z - s * axis.x},
                                 {t * axis.x * axis.z - s * axis.y, t * axis.y * axis.z + s * axis.x, t * axis.z * axis.z + c}};
        const float scales[3] = {p.sx, p.sy, p.sx};
        for (int r = 0; r < 3; r++) {
            for (int k = 0; k < 3; k++) {
                p.world[r][k] = rot[r][k] * scales[k];
            }
        }
        p.world[0][3] = p.pos.x;
        p.world[1][3] = p.pos.y;
        p.world[2][3] = p.pos.z;
        bool plantedDiffers = false;
        for (uint32_t i = 0; i < 108; i++) {
            const V3 q = quadPlace(i);
            V3 want;
            V3 got;
            V3 bad;
            const bool drawn = oldCorner(p, view, q, want);
            const bool made = newCorner(p, view, q, got, false);
            newCorner(p, view, q, bad, true);
            if (drawn != made) {
                if (failures++ < 10) {
                    printf("FAIL kind %d case %d: drawn %d made %d\n", p.kind, n, drawn, made);
                }
                continue;
            }
            if (!drawn) {
                continue;
            }
            compared++;
            // The renderers' tolerance: float rounding of the camera's inverse over the scene's distances.
            const float scale = std::fabs(want.x) + std::fabs(want.y) + std::fabs(want.z) + std::fabs(view[0][3]) + std::fabs(view[1][3]) +
                                std::fabs(view[2][3]);
            const float tol = 4e-6f * scale + 1e-3f;
            const V3 d = sub(got, want);
            if (std::fabs(d.x) > tol || std::fabs(d.y) > tol || std::fabs(d.z) > tol) {
                if (failures++ < 10) {
                    printf("FAIL kind %d case %d corner %u: (%g %g %g) against (%g %g %g)\n", p.kind, n, i, got.x, got.y, got.z, want.x,
                           want.y, want.z);
                }
            }
            const V3 e = sub(bad, want);
            plantedDiffers = plantedDiffers || std::fabs(e.x) > tol || std::fabs(e.y) > tol || std::fabs(e.z) > tol;
        }
        if (p.kind != World && plantedDiffers) {
            plantedCaught++;
        }
    }
    if (!stripeTrianglesMatch()) {
        printf("FAIL the stripe's triangles are not the strip's\n");
        failures++;
    }
    // The planted fault (the view's rotation unturned) must be refused for almost every camera.
    if (plantedCaught < 29000) {
        printf("FAIL the planted fault went unseen: caught in %d of 30000 camera-facing cases\n", plantedCaught);
        failures++;
    }
    if (failures != 0) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("particle_shape_tests: %d corners equal; planted fault refused in %d cases\n", compared, plantedCaught);
    return 0;
}
