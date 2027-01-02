#pragma once

#include <string_view>

inline constexpr std::string_view kTestSceneJson = R"json(
{
  "entities": [
    {
      "name": "TestCamera",
      "components": {
        "transform": {
          "position": [0.0, 5.0, 5.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "camera": {
          "up": [0.0, 1.0, 0.0],
          "fov": 60.0,
          "aspect_ratio": 1.7777778,
          "near": 0.1,
          "far": 100.0
        },
        "camera_follow": {
          "offset": [0.0, 4.0, 6.0],
          "smoothing": 0.25,
          "bounds": {"min": [-10.0, 1.0, -10.0], "max": [10.0, 8.0, 10.0]}
        }
      }
    },
    {
      "name": "TestLight",
      "components": {
        "transform": {
          "position": [0.0, 10.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "directional_light": {
          "direction": [-0.55, -1.0, -0.4],
          "color": [255, 245, 220, 255],
          "intensity": 1.0,
          "casts_shadows": true,
          "shadow_distance": 60.0
        }
      }
    },
    {
      "name": "TestPointLight",
      "components": {
        "transform": {
          "position": [2.0, 4.0, -1.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "point_light": {
          "color": [255, 180, 120, 255],
          "intensity": 1.5,
          "constant": 1.0,
          "linear": 0.14,
          "quadratic": 0.07,
          "range": 12.5,
          "casts_shadows": true
        }
      }
    },
    {
      "name": "TestSpotLight",
      "components": {
        "transform": {
          "position": [-2.0, 5.0, 1.0],
          "rotation": [-1.5, 0.0, 0.25],
          "scale": [1.0, 1.0, 1.0]
        },
        "spot_light": {
          "color": [200, 220, 255, 255],
          "intensity": 3.0,
          "constant": 0.5,
          "linear": 0.2,
          "quadratic": 0.1,
          "range": 9.5,
          "inner_angle": 12.5,
          "outer_angle": 27.5,
          "casts_shadows": true
        }
      }
    },
    {
      "name": "TestBox",
      "components": {
        "transform": {
          "position": [0.0, 3.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "cube": {
          "size": [1.0, 1.0, 1.0]
        },
        "collision_shape": {
          "type": "box",
          "box_half_extents": [0.5, 0.5, 0.5]
        },
        "rigid_body": {
          "motion_type": "dynamic",
          "mass": 1.0,
          "linear_damping": 0.05,
          "angular_damping": 0.05,
          "friction": 0.5,
          "restitution": 0.3,
          "enable_ccd": false,
          "use_gravity": true,
          "gravity_scale": 1.0,
          "layer": "obstacle"
        }
      }
    },
    {
      "name": "TestSphere",
      "components": {
        "transform": {
          "position": [-2.5, 0.5, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "sphere": {
          "radius": 0.5
        }
      }
    },
    {
      "name": "TestTimer",
      "components": {
        "timer": {
          "remaining": 5.0,
          "duration": 5.0,
          "repeat": false,
          "expired": false
        },
        "cooldown": {
          "remaining": 2.0,
          "duration": 2.0
        }
      }
    },
    {
      "name": "TestGraphNode",
      "components": {
        "graph_node": {
          "label": "MainNode",
          "order": 1
        }
      }
    },
    {
      "name": "TestGraphEdge",
      "components": {
        "graph_edge_weight": {
          "weight": 0.75,
          "tag": "strong"
        }
      }
    },
    {
      "name": "TestSteering",
      "components": {
        "transform": {
          "position": [7.0, 0.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "steering_agent": {
          "max_speed": 5.0,
          "max_force": 10.0,
          "mass": 1.5
        },
        "steering_target": {
          "position": [1.0, 0.0, 3.0]
        }
      }
    },
    {
      "name": "TestFSMAgent",
      "components": {
        "fsm_agent": {
          "initial_state": "idle"
        }
      }
    },
    {
      "name": "TestGOAPAgent",
      "components": {
        "goap_agent": {}
      }
    },
    {
      "name": "TestBTree",
      "components": {
        "behavior_tree": {
          "tick_interval": 0.1
        }
      }
    },
    {
      "name": "TestUtility",
      "components": {
        "utility_agent": {}
      }
    },
    {
      "name": "TestGrid",
      "components": {
        "grid_position": { "x": 2, "z": 3 }
      }
    },
    {
      "name": "TestQuad",
      "components": {
        "transform": {
          "position": [3.0, 0.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "quad": {
          "size": [2.0, 3.0]
        }
      }
    },
    {
      "name": "TestCapsule",
      "components": {
        "transform": {
          "position": [5.0, 0.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "capsule": {
          "radius": 0.4,
          "height": 1.5
        }
      }
    },
    {
      "name": "TestParticles",
      "components": {
        "transform": {
          "position": [0.0, 0.0, 5.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "particle_emitter": {
          "rate": 30.0,
          "lifetime": 0.6,
          "speed": 2.5,
          "start_size": 0.08,
          "spread": 0.6,
          "direction": [0.0, 1.0, 0.0],
          "color_start": [255, 200, 80, 255],
          "color_end": [255, 80, 30, 0],
          "emitting": false
        }
      }
    },
    {
      "name": "TestTween",
      "components": {
        "tween": {
          "elapsed": 0.0,
          "duration": 2.0,
          "from": 0.0,
          "to": 1.0,
          "easing": 0,
          "value": 0.0,
          "done": false
        }
      }
    },
    {
      "name": "TestMaterial",
      "components": {
        "material": {
          "color": [200, 100, 50, 255],
          "cast_shadow": true,
          "double_sided": true,
          "alpha_cutoff": 0.5,
          "metallic": 0.75,
          "roughness": 0.25,
          "normal_scale": 0.5,
          "occlusion_strength": 0.75,
          "emissive": [255, 120, 0, 255],
          "emissive_strength": 4.0
        }
      }
    },
    {
      "name": "TestVelocity",
      "components": {
        "transform": {
          "position": [0.0, 0.0, -3.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "physics_velocity": {
          "linear": [1.0, 0.0, 0.0],
          "angular": [0.0, 0.5, 0.0]
        }
      }
    },
    {
      "name": "TestShape",
      "components": {
        "transform": {
          "position": [-3.0, 0.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "collision_shape": {
          "type": "mesh",
          "mesh_path": "models/cube.glb",
          "offset": [0.0, 0.1, 0.0]
        }
      }
    },
    {
      "name": "TestCharacter",
      "components": {
        "transform": {
          "position": [4.0, 0.0, 0.0],
          "rotation": [0.0, 0.0, 0.0],
          "scale": [1.0, 1.0, 1.0]
        },
        "collision_shape": {
          "type": "capsule"
        },
        "character_body": {
          "max_slope_deg": 40.0,
          "step_height": 0.3,
          "stick_to_floor": 0.4,
          "mass": 60.0,
          "layer": "enemy",
          "inner_body": false
        },
        "gravity": {
          "acceleration": [0.0, -5.0, 0.0]
        }
      }
    },
    {
      "name": "TestAudio",
      "components": {
        "sound_effect": {
          "path": "audio/sfx/jump.wav"
        }
      }
    },
    {
      "name": "TestMesh",
      "components": {
        "mesh": {
          "path": "models/cube.glb"
        }
      }
    },
    {
      "name": "TestAnimated",
      "components": {
        "skeletal_animation_set": {
          "path": "models/character.glb"
        },
        "animation": {
          "clip": "Walk",
          "speed": 1.5,
          "loop": false,
          "playing": true
        }
      }
    },
    {
      "name": "TestAlbedo",
      "components": {
        "albedo": {
          "path": "textures/checker.png"
        },
        "normal_map": {
          "path": "textures/normal.png"
        },
        "orm_map": {
          "path": "textures/orm.png"
        },
        "emissive_map": {
          "path": "textures/emissive.png"
        }
      }
    },
    {
      "name": "TestSurfaceShader",
      "components": {
        "shader": {
          "path": "shaders/water.wgsl"
        }
      }
    },
    {
      "name": "TestSurfaceInputs",
      "components": {
        "shader": {
          "path": "tests/scene_equivalence/shaders/fixture.wgsl",
          "flags": ["WIND"],
          "textures": {"noise": "textures/checker.png"},
          "params": {"tint": [255, 0, 0, 255], "wind": 0.5}
        }
      }
    },
    {
      "name": "TestHidden",
      "components": {
        "hidden": {},
        "replicated": {"movement": false}
      }
    },
    {
      "name": "TestFont",
      "components": {
        "font": {
          "path": "fonts/display.ttf"
        }
      }
    },
    {
      "name": "TestMusic",
      "components": {
        "music": {
          "path": "audio/music/theme.ogg",
          "loop": true
        }
      }
    },
    {
      "name": "TestTilemapRegistry",
      "components": {
        "tileset": {
          "tiles": {},
          "name_to_id": {}
        }
      }
    },
    {
      "name": "TestTilemapAtlas",
      "components": {
        "sprite_atlas": {
          "texture_path": "textures/tileset.png",
          "image_width_px": 128,
          "image_height_px": 128
        },
        "material": {
          "color": [255, 255, 255, 255],
          "cast_shadow": true
        }
      }
    },
    {
      "name": "TestTilemap",
      "components": {
        "tilemap": {
          "width": 10,
          "height": 10,
          "tile_size_px": 16,
          "pixels_per_world_unit": 32.0,
          "tile_ids": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        }
      },
      "refs": {
        "use_registry": "TestTilemapRegistry",
        "use_sprite_atlas": "TestTilemapAtlas"
      }
    },
    {
      "name": "TestPathAgent",
      "components": {
        "path_agent": {
          "arrival_radius": 0.5
        }
      }
    },
    {
      "name": "TestPathFollow",
      "components": {
        "path_follow": {
          "speed": 4.0
        }
      }
    },
    {
      "name": "TestPathAutoReplan",
      "components": {
        "path_auto_replan": {
          "goal": [3.0, 0.0, 5.0],
          "interval": 0.5
        }
      }
    },
    {
      "name": "TestUIPanel",
      "components": {
        "ui_rect": [10.0, 20.0, 200.0, 100.0],
        "ui_element": {"z_index": 5, "visible": true},
        "panel": {"color": [40, 46, 40, 255], "border_color": [90, 100, 90, 255], "border_thickness": 2.0, "roundness": 0.1, "texture": "textures/checker.png"}
      }
    },
    {
      "name": "TestUIButton",
      "components": {
        "ui_rect": [10.0, 140.0, 160.0, 48.0],
        "button": {
          "label": "OK",
          "font_size": 22.0,
          "normal": [70, 140, 70, 255],
          "hover": [56, 64, 56, 255],
          "pressed_color": [40, 46, 40, 255],
          "border_color": [90, 100, 90, 255],
          "text_color": [220, 225, 220, 255],
          "roundness": 0.25,
          "texture": "textures/checker.png",
          "icon": {"texture": "textures/checker.png"}
        }
      }
    },
    {
      "name": "TestUIProgressBar",
      "components": {
        "ui_rect": [10.0, 200.0, 200.0, 24.0],
        "progress_bar": {
          "value": 0.6,
          "min": 0.0,
          "max": 1.0,
          "fill_color": [70, 140, 70, 255],
          "track_color": [18, 20, 18, 235],
          "border_color": [90, 100, 90, 255],
          "border_thickness": 2.0,
          "roundness": 0.35
        }
      }
    },
    {
      "name": "TestUISpinner",
      "components": {
        "ui_rect": [10.0, 240.0, 48.0, 48.0],
        "spinner": {"color": [70, 140, 70, 255], "radius": 18.0, "dot_radius": 4.0, "dots": 8, "speed": 6.0}
      }
    },
    {
      "name": "TestUIImage",
      "components": {
        "ui_rect": [70.0, 240.0, 48.0, 48.0],
        "image": {"texture": "textures/checker.png", "fit": "fill", "source": [32.0, 0.0, 32.0, 32.0], "tint": [255, 128, 64, 200]}
      }
    },
    {
      "name": "TestUIStack",
      "components": {
        "ui_rect": [10.0, 300.0, 200.0, 100.0],
        "stack": {"spacing": 8.0, "padding": 4.0, "stretch": true}
      }
    },
    {
      "name": "TestUIAnchor",
      "components": {
        "ui_rect": [0.0, 0.0, 120.0, 30.0],
        "ui_anchor": {"anchor": [1.0, 1.0], "pivot": [-1.0, -1.0], "offset": [12.0, 12.0]}
      }
    },
    {
      "name": "TestUIScrollRect",
      "components": {
        "ui_rect": [10.0, 420.0, 200.0, 150.0],
        "scroll_rect": {
          "vertical": true,
          "horizontal": false,
          "scrollbar_thickness": 10.0,
          "wheel_speed": 28.0,
          "track_color": [18, 20, 18, 235],
          "thumb_color": [56, 64, 56, 255]
        }
      }
    },
    {
      "name": "TestUIModal",
      "components": {
        "ui_rect": [300.0, 100.0, 400.0, 300.0],
        "modal": {"open": true, "backdrop_color": [6, 8, 6, 200], "close_on_backdrop": false}
      }
    },
    {
      "name": "TestUILabel",
      "components": {
        "ui_rect": [10.0, 580.0, 200.0, 28.0],
        "label": {"text": "Hello", "font_size": 24.0, "color": [200, 210, 200, 255]}
      }
    },
    {
      "name": "TestUISlider",
      "components": {
        "ui_rect": [10.0, 620.0, 200.0, 24.0],
        "slider": {"value": 0.75, "min": 0.0, "max": 1.0, "step": 0.05}
      }
    },
    {
      "name": "TestUICheckbox",
      "components": {
        "ui_rect": [10.0, 652.0, 200.0, 24.0],
        "checkbox": {"checked": true, "label": "Mute", "font_size": 18.0, "box_size": 20.0}
      }
    },
    {
      "name": "TestUIRadio",
      "components": {
        "ui_rect": [10.0, 684.0, 200.0, 24.0],
        "radio": {"group": "difficulty", "value": "hard", "selected": true, "label": "Hard", "font_size": 18.0, "radius": 12.0}
      }
    },
    {
      "name": "TestUITextInput",
      "components": {
        "ui_rect": [10.0, 716.0, 200.0, 28.0],
        "text_input": {"text": "Hello", "placeholder": "Name", "max_length": 32, "font_size": 18.0}
      }
    },
    {
      "name": "TestUITextArea",
      "components": {
        "ui_rect": [10.0, 752.0, 200.0, 80.0],
        "text_area": {"text": "Line1", "placeholder": "Notes", "max_length": 128, "font_size": 18.0, "line_spacing": 5.0}
      }
    },
    {
      "name": "TestUIDropdown",
      "components": {
        "ui_rect": [10.0, 840.0, 200.0, 28.0],
        "dropdown": {"placeholder": "Choose", "font_size": 18.0, "row_height": 30.0}
      }
    }
  ]
}
)json";

inline constexpr std::string_view kTestSceneScript = R"as(
void OnInit(Entity self) {
    Entity camera = CreateNamedEntity("TestCamera");
    Transform@ ct = camera.AddTransform();
    ct.position = vec3(0.0f, 5.0f, 5.0f);
    ct.rotation = vec3(0.0f, 0.0f, 0.0f);
    ct.scale = vec3(1.0f, 1.0f, 1.0f);
    Camera@ cc = camera.AddCamera();
    cc.up = vec3(0.0f, 1.0f, 0.0f);
    cc.fov = 60.0f;
    cc.aspect_ratio = 1.7777778f;
    cc.near_plane = 0.1f;
    cc.far_plane = 100.0f;
    CameraFollow@ cf = camera.AddCameraFollow();
    cf.offset = vec3(0.0f, 4.0f, 6.0f);
    cf.smoothing = 0.25f;
    cf.use_bounds = true;
    cf.bounds_min = vec3(-10.0f, 1.0f, -10.0f);
    cf.bounds_max = vec3(10.0f, 8.0f, 10.0f);

    Entity light = CreateNamedEntity("TestLight");
    Transform@ lt = light.AddTransform();
    lt.position = vec3(0.0f, 10.0f, 0.0f);
    lt.rotation = vec3(0.0f, 0.0f, 0.0f);
    lt.scale = vec3(1.0f, 1.0f, 1.0f);
    DirectionalLight@ dl = light.AddDirectionalLight();
    dl.direction = vec3(-0.55f, -1.0f, -0.4f);
    dl.color = MakeRgba(255, 245, 220, 255);
    dl.intensity = 1.0f;
    dl.casts_shadows = true;
    dl.shadow_distance = 60.0f;

    Entity plight = CreateNamedEntity("TestPointLight");
    Transform@ plt = plight.AddTransform();
    plt.position = vec3(2.0f, 4.0f, -1.0f);
    plt.rotation = vec3(0.0f, 0.0f, 0.0f);
    plt.scale = vec3(1.0f, 1.0f, 1.0f);
    PointLight@ pl = plight.AddPointLight();
    pl.color = MakeRgba(255, 180, 120, 255);
    pl.intensity = 1.5f;
    pl.constant = 1.0f;
    pl.linear = 0.14f;
    pl.quadratic = 0.07f;
    pl.range = 12.5f;
    pl.casts_shadows = true;

    Entity slight = CreateNamedEntity("TestSpotLight");
    Transform@ slt = slight.AddTransform();
    slt.position = vec3(-2.0f, 5.0f, 1.0f);
    slt.rotation = vec3(-1.5f, 0.0f, 0.25f);
    slt.scale = vec3(1.0f, 1.0f, 1.0f);
    SpotLight@ sl = slight.AddSpotLight();
    sl.color = MakeRgba(200, 220, 255, 255);
    sl.intensity = 3.0f;
    sl.constant = 0.5f;
    sl.linear = 0.2f;
    sl.quadratic = 0.1f;
    sl.range = 9.5f;
    sl.inner_angle = 12.5f;
    sl.outer_angle = 27.5f;
    sl.casts_shadows = true;

    Entity box = CreateNamedEntity("TestBox");
    Transform@ bt = box.AddTransform();
    bt.position = vec3(0.0f, 3.0f, 0.0f);
    bt.rotation = vec3(0.0f, 0.0f, 0.0f);
    bt.scale = vec3(1.0f, 1.0f, 1.0f);
    CubePrimitive@ bc = box.AddCubePrimitive();
    bc.size = vec3(1.0f, 1.0f, 1.0f);
    // CollisionShape must be added before RigidBody so the Jolt OnSet<RigidBody> observer finds it.
    CollisionShape@ bcs = box.AddCollisionShape();
    bcs.offset = vec3(0.0f, 0.0f, 0.0f);
    RigidBody@ br = box.AddRigidBody();
    br.mass = 1.0f;
    br.friction = 0.5f;
    br.restitution = 0.3f;
    br.use_gravity = true;
    br.gravity_scale = 1.0f;
    br.layer = Layer_Obstacle;

    Entity sphere = CreateNamedEntity("TestSphere");
    Transform@ st = sphere.AddTransform();
    st.position = vec3(-2.5f, 0.5f, 0.0f);
    st.rotation = vec3(0.0f, 0.0f, 0.0f);
    st.scale = vec3(1.0f, 1.0f, 1.0f);
    SpherePrimitive@ ss = sphere.AddSpherePrimitive();
    ss.radius = 0.5f;

    Entity timer_ent = CreateNamedEntity("TestTimer");
    Timer@ tt = timer_ent.AddTimer();
    tt.remaining = 5.0f;
    tt.duration = 5.0f;
    tt.repeat = false;
    tt.expired = false;
    Cooldown@ tc = timer_ent.AddCooldown();
    tc.remaining = 2.0f;
    tc.duration = 2.0f;

    Entity graph_node_ent = CreateNamedEntity("TestGraphNode");
    GraphNode@ gn = graph_node_ent.AddGraphNode();
    gn.label = "MainNode";
    gn.order = 1;

    Entity graph_edge_ent = CreateNamedEntity("TestGraphEdge");
    GraphEdgeWeight@ gew = graph_edge_ent.AddGraphEdgeWeight();
    gew.weight = 0.75f;
    gew.tag = "strong";

    Entity steering_ent = CreateNamedEntity("TestSteering");
    Transform@ stt = steering_ent.AddTransform();
    stt.position = vec3(7.0f, 0.0f, 0.0f);
    stt.rotation = vec3(0.0f, 0.0f, 0.0f);
    stt.scale = vec3(1.0f, 1.0f, 1.0f);
    SteeringAgent@ sa = steering_ent.AddSteeringAgent();
    sa.max_speed = 5.0f;
    sa.max_force = 10.0f;
    sa.mass = 1.5f;
    SteeringTarget@ stg = steering_ent.AddSteeringTarget();
    stg.position = vec3(1.0f, 0.0f, 3.0f);

    Entity fsm_ent = CreateNamedEntity("TestFSMAgent");
    FSMAgent@ fsm = fsm_ent.AddFSMAgent();
    fsm.current_state = "idle";

    Entity goap_ent = CreateNamedEntity("TestGOAPAgent");
    GOAPAgent@ goap = goap_ent.AddGOAPAgent();
    goap.needs_replan = true;

    Entity bt_ent = CreateNamedEntity("TestBTree");
    BehaviorTree@ btree = bt_ent.AddBehaviorTree();
    btree.tick_interval = 0.1f;

    Entity utility_ent = CreateNamedEntity("TestUtility");
    utility_ent.AddUtilityAgent();

    Entity grid_ent = CreateNamedEntity("TestGrid");
    GridPosition@ gp = grid_ent.AddGridPosition();
    gp.x = 2;
    gp.z = 3;

    Entity quad = CreateNamedEntity("TestQuad");
    Transform@ qt = quad.AddTransform();
    qt.position = vec3(3.0f, 0.0f, 0.0f);
    qt.rotation = vec3(0.0f, 0.0f, 0.0f);
    qt.scale = vec3(1.0f, 1.0f, 1.0f);
    QuadPrimitive@ qp = quad.AddQuadPrimitive();
    qp.size = vec2(2.0f, 3.0f);

    Entity capsule = CreateNamedEntity("TestCapsule");
    Transform@ cat = capsule.AddTransform();
    cat.position = vec3(5.0f, 0.0f, 0.0f);
    cat.rotation = vec3(0.0f, 0.0f, 0.0f);
    cat.scale = vec3(1.0f, 1.0f, 1.0f);
    CapsulePrimitive@ cp = capsule.AddCapsulePrimitive();
    cp.radius = 0.4f;
    cp.height = 1.5f;

    Entity particles = CreateNamedEntity("TestParticles");
    Transform@ pt = particles.AddTransform();
    pt.position = vec3(0.0f, 0.0f, 5.0f);
    pt.rotation = vec3(0.0f, 0.0f, 0.0f);
    pt.scale = vec3(1.0f, 1.0f, 1.0f);
    ParticleEmitter@ pe = particles.AddParticleEmitter();
    pe.rate = 30.0f;
    pe.particleLifetime = 0.6f;
    pe.speed = 2.5f;
    pe.startSize = 0.08f;
    pe.spread = 0.6f;
    pe.direction = vec3(0.0f, 1.0f, 0.0f);
    pe.colorStart = MakeRgba(255, 200, 80, 255);
    pe.colorEnd = MakeRgba(255, 80, 30, 0);
    pe.emitting = false;

    Entity tween_ent = CreateNamedEntity("TestTween");
    Tween@ tw = tween_ent.AddTween();
    tw.elapsed = 0.0f;
    tw.duration = 2.0f;
    tw.from = 0.0f;
    tw.to = 1.0f;
    tw.easing = Easing_Linear;
    tw.value = 0.0f;
    tw.done = false;

    Entity material_ent = CreateNamedEntity("TestMaterial");
    Material@ mat = material_ent.AddMaterial();
    mat.color = MakeRgba(200, 100, 50, 255);
    mat.cast_shadow = true;
    mat.double_sided = true;
    mat.alpha_cutoff = 0.5f;
    mat.metallic = 0.75f;
    mat.roughness = 0.25f;
    mat.normal_scale = 0.5f;
    mat.occlusion_strength = 0.75f;
    mat.emissive = MakeRgba(255, 120, 0, 255);
    mat.emissive_strength = 4.0f;

    Entity velocity = CreateNamedEntity("TestVelocity");
    Transform@ vt = velocity.AddTransform();
    vt.position = vec3(0.0f, 0.0f, -3.0f);
    vt.rotation = vec3(0.0f, 0.0f, 0.0f);
    vt.scale = vec3(1.0f, 1.0f, 1.0f);
    PhysicsVelocity@ pv = velocity.AddPhysicsVelocity();
    pv.linear = vec3(1.0f, 0.0f, 0.0f);
    pv.angular = vec3(0.0f, 0.5f, 0.0f);

    Entity shape = CreateNamedEntity("TestShape");
    Transform@ sht = shape.AddTransform();
    sht.position = vec3(-3.0f, 0.0f, 0.0f);
    sht.rotation = vec3(0.0f, 0.0f, 0.0f);
    sht.scale = vec3(1.0f, 1.0f, 1.0f);
    CollisionShape@ cs = shape.AddCollisionShape();
    cs.type = Shape_Mesh;
    cs.mesh_path = "models/cube.glb";
    cs.offset = vec3(0.0f, 0.1f, 0.0f);

    Entity character = CreateNamedEntity("TestCharacter");
    Transform@ cht = character.AddTransform();
    cht.position = vec3(4.0f, 0.0f, 0.0f);
    cht.rotation = vec3(0.0f, 0.0f, 0.0f);
    cht.scale = vec3(1.0f, 1.0f, 1.0f);
    CollisionShape@ chs = character.AddCollisionShape();
    chs.type = Shape_Capsule;
    CharacterBody@ cb = character.AddCharacterBody();
    cb.max_slope_deg = 40.0f;
    cb.step_height = 0.3f;
    cb.stick_to_floor = 0.4f;
    cb.mass = 60.0f;
    cb.layer = Layer_Enemy;
    cb.inner_body = false;
    Gravity@ grav = character.AddGravity();
    grav.acceleration = vec3(0.0f, -5.0f, 0.0f);

    Entity audio = CreateNamedEntity("TestAudio");
    audio.AddSoundEffect();
    audio.SetSound("audio/sfx/jump.wav");

    Entity mesh_ent = CreateNamedEntity("TestMesh");
    mesh_ent.SetMesh("models/cube.glb");

    Entity anim_ent = CreateNamedEntity("TestAnimated");
    anim_ent.SetAnimationSet("models/character.glb");
    AnimationPlayer@ ap = anim_ent.AddAnimationPlayer();
    ap.clip = "Walk";
    ap.speed = 1.5f;
    ap.loop = false;
    ap.playing = true;

    Entity albedo_ent = CreateNamedEntity("TestAlbedo");
    albedo_ent.SetAlbedo("textures/checker.png");
    albedo_ent.SetNormalMap("textures/normal.png");
    albedo_ent.SetOrmMap("textures/orm.png");
    albedo_ent.SetEmissiveMap("textures/emissive.png");

    Entity surface_shader_ent = CreateNamedEntity("TestSurfaceShader");
    surface_shader_ent.SetSurfaceShader("shaders/water.wgsl");

    Entity surface_inputs_ent = CreateNamedEntity("TestSurfaceInputs");
    surface_inputs_ent.SetSurfaceShader("tests/scene_equivalence/shaders/fixture.wgsl");
    surface_inputs_ent.SetSurfaceFlag("WIND", true);
    surface_inputs_ent.SetSurfaceTexture("noise", "textures/checker.png");
    surface_inputs_ent.SetSurfaceParam("tint", vec4(1, 0, 0, 1));
    surface_inputs_ent.SetSurfaceParam("wind", vec4(0.5, 0, 0, 0));

    Entity hidden_ent = CreateNamedEntity("TestHidden");
    SetHidden(hidden_ent, true);
    SetReplicatedInPlace("TestHidden");

    Entity font_ent = CreateNamedEntity("TestFont");
    font_ent.SetFont("fonts/display.ttf");

    Entity music_ent = CreateNamedEntity("TestMusic");
    Music@ mus = music_ent.AddMusic();
    mus.loop = true;
    music_ent.SetMusicTrack("audio/music/theme.ogg");

    Entity tm_registry = CreateNamedEntity("TestTilemapRegistry");
    tm_registry.AddTileSet();

    Entity tm_atlas = CreateNamedEntity("TestTilemapAtlas");
    SpriteAtlas@ atlas_sa = tm_atlas.AddSpriteAtlas();
    atlas_sa.texture_path = "textures/tileset.png";
    atlas_sa.image_width_px = 128;
    atlas_sa.image_height_px = 128;
    Material@ atlas_mat = tm_atlas.AddMaterial();
    atlas_mat.color = MakeRgba(255, 255, 255, 255);
    atlas_mat.cast_shadow = true;

    Entity tilemap = CreateNamedEntity("TestTilemap");
    tilemap.AddTilemap();

    Entity path_agent_ent = CreateNamedEntity("TestPathAgent");
    PathAgent@ pa = path_agent_ent.AddPathAgent();
    pa.arrival_radius = 0.5f;

    Entity path_follow_ent = CreateNamedEntity("TestPathFollow");
    PathFollow@ pf = path_follow_ent.AddPathFollow();
    pf.speed = 4.0f;

    Entity path_replan_ent = CreateNamedEntity("TestPathAutoReplan");
    PathAutoReplan@ pr = path_replan_ent.AddPathAutoReplan();
    pr.goal = vec3(3.0f, 0.0f, 5.0f);
    pr.interval = 0.5f;

    // --- UI (script-registered components authorable in all three paths) ---
    Entity ui_panel = CreateNamedEntity("TestUIPanel");
    UIRect@ panel_rect = ui_panel.AddUIRect();
    panel_rect.rect.x = 10.0f;
    panel_rect.rect.y = 20.0f;
    panel_rect.rect.w = 200.0f;
    panel_rect.rect.h = 100.0f;
    UIElement@ panel_elem = ui_panel.AddUIElement();
    panel_elem.z_index = 5;
    panel_elem.visible = true;
    Panel@ panel = ui_panel.AddPanel();
    panel.color = MakeRgba(40, 46, 40, 255);
    panel.border_color = MakeRgba(90, 100, 90, 255);
    panel.border_thickness = 2.0f;
    panel.roundness = 0.1f;
    ui_panel.SetPanelTexture("textures/checker.png");

    Entity ui_button = CreateNamedEntity("TestUIButton");
    UIRect@ button_rect = ui_button.AddUIRect();
    button_rect.rect.x = 10.0f;
    button_rect.rect.y = 140.0f;
    button_rect.rect.w = 160.0f;
    button_rect.rect.h = 48.0f;
    Button@ button = ui_button.AddButton();
    button.label = "OK";
    button.font_size = 22.0f;
    button.normal = MakeRgba(70, 140, 70, 255);
    button.hover = MakeRgba(56, 64, 56, 255);
    button.pressed_color = MakeRgba(40, 46, 40, 255);
    button.border_color = MakeRgba(90, 100, 90, 255);
    button.text_color = MakeRgba(220, 225, 220, 255);
    button.roundness = 0.25f;
    ui_button.SetButtonTexture("textures/checker.png");
    ui_button.SetButtonIcon("textures/checker.png");

    Entity ui_progress = CreateNamedEntity("TestUIProgressBar");
    UIRect@ progress_rect = ui_progress.AddUIRect();
    progress_rect.rect.x = 10.0f;
    progress_rect.rect.y = 200.0f;
    progress_rect.rect.w = 200.0f;
    progress_rect.rect.h = 24.0f;
    ProgressBar@ progress = ui_progress.AddProgressBar();
    progress.value = 0.6f;
    progress.min = 0.0f;
    progress.max = 1.0f;
    progress.fill_color = MakeRgba(70, 140, 70, 255);
    progress.track_color = MakeRgba(18, 20, 18, 235);
    progress.border_color = MakeRgba(90, 100, 90, 255);
    progress.border_thickness = 2.0f;
    progress.roundness = 0.35f;

    Entity ui_spinner = CreateNamedEntity("TestUISpinner");
    UIRect@ spinner_rect = ui_spinner.AddUIRect();
    spinner_rect.rect.x = 10.0f;
    spinner_rect.rect.y = 240.0f;
    spinner_rect.rect.w = 48.0f;
    spinner_rect.rect.h = 48.0f;
    Spinner@ spinner = ui_spinner.AddSpinner();
    spinner.color = MakeRgba(70, 140, 70, 255);
    spinner.radius = 18.0f;
    spinner.dot_radius = 4.0f;
    spinner.dots = 8;
    spinner.speed = 6.0f;

    Entity ui_image = CreateNamedEntity("TestUIImage");
    UIRect@ image_rect = ui_image.AddUIRect();
    image_rect.rect.x = 70.0f;
    image_rect.rect.y = 240.0f;
    image_rect.rect.w = 48.0f;
    image_rect.rect.h = 48.0f;
    Image@ image = ui_image.AddImage();
    image.fit = FitMode_Fill;
    image.source.x = 32.0f;
    image.source.y = 0.0f;
    image.source.w = 32.0f;
    image.source.h = 32.0f;
    image.tint = MakeRgba(255, 128, 64, 200);
    ui_image.SetImageTexture("textures/checker.png");

    Entity ui_stack = CreateNamedEntity("TestUIStack");
    UIRect@ stack_rect = ui_stack.AddUIRect();
    stack_rect.rect.x = 10.0f;
    stack_rect.rect.y = 300.0f;
    stack_rect.rect.w = 200.0f;
    stack_rect.rect.h = 100.0f;
    Stack@ stack = ui_stack.AddStack();
    stack.spacing = 8.0f;
    stack.padding = 4.0f;
    stack.stretch = true;

    Entity ui_anchor = CreateNamedEntity("TestUIAnchor");
    UIRect@ anchor_rect = ui_anchor.AddUIRect();
    anchor_rect.rect.w = 120.0f;
    anchor_rect.rect.h = 30.0f;
    UIAnchor@ anchor = ui_anchor.AddUIAnchor();
    anchor.anchor.x = 1.0f;
    anchor.anchor.y = 1.0f;
    anchor.offset.x = 12.0f;
    anchor.offset.y = 12.0f;

    Entity ui_scroll = CreateNamedEntity("TestUIScrollRect");
    UIRect@ scroll_rect = ui_scroll.AddUIRect();
    scroll_rect.rect.x = 10.0f;
    scroll_rect.rect.y = 420.0f;
    scroll_rect.rect.w = 200.0f;
    scroll_rect.rect.h = 150.0f;
    ScrollRect@ scroll = ui_scroll.AddScrollRect();
    scroll.vertical = true;
    scroll.horizontal = false;
    scroll.scrollbar_thickness = 10.0f;
    scroll.wheel_speed = 28.0f;
    scroll.track_color = MakeRgba(18, 20, 18, 235);
    scroll.thumb_color = MakeRgba(56, 64, 56, 255);

    Entity ui_modal = CreateNamedEntity("TestUIModal");
    UIRect@ modal_rect = ui_modal.AddUIRect();
    modal_rect.rect.x = 300.0f;
    modal_rect.rect.y = 100.0f;
    modal_rect.rect.w = 400.0f;
    modal_rect.rect.h = 300.0f;
    Modal@ modal = ui_modal.AddModal();
    modal.open = true;
    modal.backdrop_color = MakeRgba(6, 8, 6, 200);
    modal.close_on_backdrop = false;

    Entity ui_label = CreateNamedEntity("TestUILabel");
    UIRect@ label_rect = ui_label.AddUIRect();
    label_rect.rect.x = 10.0f;
    label_rect.rect.y = 580.0f;
    label_rect.rect.w = 200.0f;
    label_rect.rect.h = 28.0f;
    Label@ label = ui_label.AddLabel();
    label.text = "Hello";
    label.font_size = 24.0f;
    label.color = MakeRgba(200, 210, 200, 255);

    Entity ui_slider = CreateNamedEntity("TestUISlider");
    UIRect@ slider_rect = ui_slider.AddUIRect();
    slider_rect.rect.x = 10.0f;
    slider_rect.rect.y = 620.0f;
    slider_rect.rect.w = 200.0f;
    slider_rect.rect.h = 24.0f;
    Slider@ slider = ui_slider.AddSlider();
    slider.value = 0.75f;
    slider.min = 0.0f;
    slider.max = 1.0f;
    slider.step = 0.05f;

    Entity ui_checkbox = CreateNamedEntity("TestUICheckbox");
    UIRect@ checkbox_rect = ui_checkbox.AddUIRect();
    checkbox_rect.rect.x = 10.0f;
    checkbox_rect.rect.y = 652.0f;
    checkbox_rect.rect.w = 200.0f;
    checkbox_rect.rect.h = 24.0f;
    Checkbox@ checkbox = ui_checkbox.AddCheckbox();
    checkbox.checked = true;
    checkbox.label = "Mute";
    checkbox.font_size = 18.0f;
    checkbox.box_size = 20.0f;

    Entity ui_radio = CreateNamedEntity("TestUIRadio");
    UIRect@ radio_rect = ui_radio.AddUIRect();
    radio_rect.rect.x = 10.0f;
    radio_rect.rect.y = 684.0f;
    radio_rect.rect.w = 200.0f;
    radio_rect.rect.h = 24.0f;
    Radio@ radio = ui_radio.AddRadio();
    radio.group = "difficulty";
    radio.value = "hard";
    radio.selected = true;
    radio.label = "Hard";
    radio.font_size = 18.0f;
    radio.radius = 12.0f;

    Entity ui_text_input = CreateNamedEntity("TestUITextInput");
    UIRect@ text_input_rect = ui_text_input.AddUIRect();
    text_input_rect.rect.x = 10.0f;
    text_input_rect.rect.y = 716.0f;
    text_input_rect.rect.w = 200.0f;
    text_input_rect.rect.h = 28.0f;
    TextInput@ text_input = ui_text_input.AddTextInput();
    text_input.text = "Hello";
    text_input.placeholder = "Name";
    text_input.max_length = 32;
    text_input.font_size = 18.0f;

    Entity ui_text_area = CreateNamedEntity("TestUITextArea");
    UIRect@ text_area_rect = ui_text_area.AddUIRect();
    text_area_rect.rect.x = 10.0f;
    text_area_rect.rect.y = 752.0f;
    text_area_rect.rect.w = 200.0f;
    text_area_rect.rect.h = 80.0f;
    TextArea@ text_area = ui_text_area.AddTextArea();
    text_area.text = "Line1";
    text_area.placeholder = "Notes";
    text_area.max_length = 128;
    text_area.font_size = 18.0f;
    text_area.line_spacing = 5.0f;

    Entity ui_dropdown = CreateNamedEntity("TestUIDropdown");
    UIRect@ dropdown_rect = ui_dropdown.AddUIRect();
    dropdown_rect.rect.x = 10.0f;
    dropdown_rect.rect.y = 840.0f;
    dropdown_rect.rect.w = 200.0f;
    dropdown_rect.rect.h = 28.0f;
    Dropdown@ dropdown = ui_dropdown.AddDropdown();
    dropdown.placeholder = "Choose";
    dropdown.font_size = 18.0f;
    dropdown.row_height = 30.0f;
}
)as";
