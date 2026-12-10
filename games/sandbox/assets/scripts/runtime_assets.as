// runtime_assets.as — Runtime Assets made by a script: a mesh and an image with no file behind them.
//
// Attached as a child script to "ScriptedPennant" (a triangle to the right of the runtime albedo quad).
//
// Demonstrates:
//   - self.CreateMesh(positions, indices)     a runtime mesh, held as an Entity; self owns it, so it goes with self
//   - mesh.UpdateMeshUVs(uvs)                 write a mesh's UVs, one per vertex (also UpdateMeshColors, UpdateMesh)
//   - self.CreateImage(width, height, pixels) a runtime image; image.UpdateImage(pixels) repaints it at the same size
//   - self.SetMesh(mesh) / SetAlbedo(image)   point an Asset Role at them, in place of a path

const int SIZE = 8;                 // the image is SIZE x SIZE pixels
const float REPAINT_SECONDS = 0.5f; // the stripes climb one pixel this often

Entity g_image;
float g_wait = REPAINT_SECONDS;
int g_step = 0;

array<Rgba> Stripes(int step) {
    array<Rgba> pixels(SIZE * SIZE);
    for (int y = 0; y < SIZE; ++y) {
        for (int x = 0; x < SIZE; ++x) {
            bool gold = ((y + step) / 2) % 2 == 0;
            pixels[y * SIZE + x] = gold ? Rgba(240, 190, 60, 255) : Rgba(170, 40, 50, 255);
        }
    }
    return pixels;
}

void OnInit(Entity self) {
    array<vec3> corners = {vec3(-0.6f, 0.6f, 0), vec3(-0.6f, -0.6f, 0), vec3(0.6f, 0, 0)};
    array<int> triangle = {0, 1, 2};
    array<vec2> uvs = {vec2(0, 0), vec2(0, 1), vec2(1, 0.5f)};
    Entity mesh = self.CreateMesh(corners, triangle);
    mesh.UpdateMeshUVs(uvs);
    self.SetMesh(mesh);

    g_image = self.CreateImage(SIZE, SIZE, Stripes(g_step));
    self.SetAlbedo(g_image);
}

void Tick(Entity self, float dt) {
    g_wait -= dt;
    if (g_wait > 0.0f) { return; }
    g_wait += REPAINT_SECONDS;
    g_image.UpdateImage(Stripes(++g_step));
}
