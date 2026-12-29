// spot_sweep.as — Gives the host entity a SpotLight and swings it from side to side over the floor.
//
// Attached as a child script to "SweepingSpotlight", which has only a Transform in the level.
//
// Demonstrates:
//   - self.AddSpotLight()     a light made by a script; its angles are degrees from the cone's axis to its side
//   - aiming it by rotation   a spot light shines along its entity's forward, -Z: a quarter turn about X would point it straight down

const float PITCH = -1.2f;        // radians about X: down and a little away from the camera
const float SWING = 0.45f;        // radians to each side
const float SWEEP_SECONDS = 4.5f; // from one side to the other

float g_time = 0.0f;

void OnInit(Entity self) {
    SpotLight@ light = self.AddSpotLight();
    light.color = Rgba(170, 205, 255, 255);
    light.intensity = 1.2f;
    light.range = 7.0f;
    light.inner_angle = 9.0f;
    light.outer_angle = 16.0f;
    light.casts_shadows = true;
}

void Tick(Entity self, float dt) {
    g_time += dt;
    while (g_time >= 2.0f * SWEEP_SECONDS) { g_time -= 2.0f * SWEEP_SECONDS; }
    float t = g_time / SWEEP_SECONDS;
    if (t > 1.0f) { t = 2.0f - t; }         // there and back
    float eased = t * t * (3.0f - 2.0f * t); // slows down at each end
    Transform@ at = self.GetTransform();
    at.rotation = vec3(PITCH, 0.0f, SWING * (2.0f * eased - 1.0f));
}
