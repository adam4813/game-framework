// slide.as — Slides the host entity to and fro along its parent's X axis, around where the level put it.
//
// Turn the parent to pick the direction: the host's Transform is local to it.

const float REACH = 1.5f;         // meters to each side
const float SLIDE_SECONDS = 3.0f; // from one side to the other

float g_time = 0.5f * SLIDE_SECONDS; // starts in the middle
float g_center = 0.0f;

void OnInit(Entity self) {
    g_center = self.GetTransform().position.x;
}

void Tick(Entity self, float dt) {
    g_time += dt;
    while (g_time >= 2.0f * SLIDE_SECONDS) { g_time -= 2.0f * SLIDE_SECONDS; }
    float t = g_time / SLIDE_SECONDS;
    if (t > 1.0f) { t = 2.0f - t; }          // there and back
    float eased = t * t * (3.0f - 2.0f * t); // slows down at each end
    Transform@ at = self.GetTransform();
    at.position = vec3(g_center + REACH * (2.0f * eased - 1.0f), at.position.y, at.position.z);
}
