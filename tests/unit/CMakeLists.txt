cmake_minimum_required(VERSION 3.30)

# Add sanity check test
add_engine_test(sanity_check_test
    sanity_check_test.cpp
)

# The built-in noise generators give the same tables and samples from a seed on every platform
add_engine_test(noise_determinism_test
    noise_determinism_test.cpp
)

add_engine_test(synth_dsp_test
    synth_dsp_test.cpp
)

add_engine_test(synth_trigger_test
    synth_trigger_test.cpp
)

# timer::Ease: endpoints, monotonicity, overshoot, and a Tween using the new curves
add_engine_test(timer_easing_test
    timer_easing_test.cpp
)

# Orthographic/perspective camera projection matrix (no GPU required)
add_engine_test(camera_projection_test
    camera_projection_test.cpp
)

# ScreenProjector: world-to-pixel projection, including points behind the camera and off the viewport
add_engine_test(screen_projector_test
    screen_projector_test.cpp
)

# Pathfinding's debug draw: path segments and waypoint markers, skipping any behind the camera
add_engine_test(path_debug_draw_test
    path_debug_draw_test.cpp
)

# AnimationPlayer playback: loop wrap, clamp and stop, speed scaling, unbound players
add_engine_test(animation_playback_test
    animation_playback_test.cpp
)

add_engine_test(skeleton_sampler_test
    skeleton_sampler_test.cpp
)

add_engine_test(skeleton_pose_test
    skeleton_pose_test.cpp
)

# The posed-vertex pool: a region per skinned model by entity, freed when it leaves, posed only when its pose moved
add_engine_test(skin_regions_test
    skin_regions_test.cpp
)

# The Canvas's letterbox in window pixels, and Canvas units to window pixels and back
add_engine_test(canvas_fit_test
    canvas_fit_test.cpp
)

# The 2D batcher: draw2d::DrawList commands as window-pixel SDF instances, batches broken on a texture or clip change
add_engine_test(canvas_batch_test
    canvas_batch_test.cpp
)

# Point and spot lights: the range a light derives from its attenuation, a spot light's cone, and what the render module
# hands the Renderer
add_engine_test(point_light_test
    point_light_test.cpp
)

# Clustered point lights: culling, cluster assignment under both projections, and which lights the budgets keep
add_engine_test(light_clusters_test
    light_clusters_test.cpp
)

# Uniform 2D grid: near queries match a brute-force scan, edge clamping, buffer reuse
add_engine_test(uniform_grid_2d_test
    uniform_grid_2d_test.cpp
)

# gfx's shader files: #include expansion and the line map behind a compile error's file:line
add_engine_test(shader_source_test
    shader_source_test.cpp
)

# The unit shapes DrawShape items are drawn with: closed, facing out, unit normals, the extents shape_size scales
add_engine_test(shape_mesh_test
    shape_mesh_test.cpp
)

# gfx's shader manifest: what shaders.json declares, the valid flag combinations and their WGSL const prelude
add_engine_test(shader_manifest_test
    shader_manifest_test.cpp
)

# The desktop's adapter choice: hardware first, else WARP or lavapipe by backend and ID, else none
add_engine_test(adapter_choice_test PRESENTATION
    adapter_choice_test.cpp
)

# The device-loss retry policy: 3 attempts about 1 s apart, more than 3 losses in 60 s a failure
add_engine_test(device_loss_policy_test PRESENTATION
    device_loss_policy_test.cpp
)

# The glTF importer: parts in file order, baked node transforms, skins and joint radii, strips and fans, materials and
# images, clips' channels, and the features that warn or fail.
add_engine_test(gltf_importer_test
    gltf_importer_test.cpp
)
target_compile_definitions(gltf_importer_test PRIVATE SANDBOX_MODELS_DIR="${CMAKE_SOURCE_DIR}/games/sandbox/assets/models")

# Image files decoded to RGBA8 on the CPU: the formats read, from a file and from memory, and what can't be decoded
add_engine_test(image_file_test
    image_file_test.cpp
)

# Font Assets and MeasureText: real widths headless, per font, used by UI layout and scripts
add_engine_test(font_test
    font_test.cpp
)

# Translucent pass: back-to-front sort, and Translucent entities leaving the opaque passes for a depth-write-off pass
add_engine_test(translucent_pass_test
    translucent_pass_test.cpp
)

# A world with no Camera: every render system iterator is finished and the missing Camera is logged once
add_engine_test(render_no_camera_test
    render_no_camera_test.cpp
)

# Extraction: the RenderFrame holds every draw (unculled), its materials, skins, lights, view and assets each Frame
add_engine_test(render_extraction_test
    render_extraction_test.cpp
)

# The Renderer's GPU cache diff: upload what is new, update what moved, evict what is gone
add_engine_test(asset_cache_test
    asset_cache_test.cpp
)

# The Renderer's CPU half over a RenderFrame: draw projection, the directional light, and which pass draws each item
add_engine_test(render_passes_test
    render_passes_test.cpp
)

# The sun's shadow views: what they cover, the pulled-back near plane, and which draws cast into them
add_engine_test(shadow_views_test
    shadow_views_test.cpp
)

# The local lights' shadow maps: which lights get one, where in the atlas, and what each map sees
add_engine_test(shadow_atlas_test
    shadow_atlas_test.cpp
)

# What changed among the shadow casters since the last Frame, over hand-built and extracted Frames
add_engine_test(draw_tracker_test
    draw_tracker_test.cpp
)

# Which tiles of the shadow atlas have to be drawn again
add_engine_test(shadow_tile_cache_test
    shadow_tile_cache_test.cpp
)

# The shadow debug views: the cascades' outlines among the Frame's lines
add_engine_test(shadow_debug_test
    shadow_debug_test.cpp
)

# The glTF overrides: what a model part draws with, from its entity's material and its own material Asset
add_engine_test(part_material_test
    part_material_test.cpp
)

# RenderSettings: its defaults, the game's config/render.json, and the copy into the RenderFrame each Frame
add_engine_test(render_settings_test
    render_settings_test.cpp
)

# The tone curve, its inverse and the sRGB conversions
add_engine_test(tone_curve_test
    tone_curve_test.cpp
)

# The BRDF table: how much of the environment a surface reflects
add_engine_test(brdf_table_test
    brdf_table_test.cpp
)

# Environment light: the SH9 of a sky, horizon and ground gradient
add_engine_test(environment_light_test
    environment_light_test.cpp
)

# PostProcess and Environment: a level's exposure, tone settings and environment light, from its JSON into the RenderFrame, gone with its scene
add_engine_test(post_process_test
    post_process_test.cpp
)

# Pipeline warm-up: the surface pipelines a RenderFrame's materials and draws need, and when its asset list moves
add_engine_test(pipeline_warm_up_test
    pipeline_warm_up_test.cpp
)

# UI Image: fit modes, atlas sub-rect, tint, fill overlay resolved into the draw list, under ScrollRect and Modal, and JSON
add_engine_test(ui_image_test
    ui_image_test.cpp
)

# The one 2D list: scene overlays, UI and debug overlays reach the RenderFrame through one flush, in layer order
add_engine_test(ui_draw_list_test
    ui_draw_list_test.cpp
)

# Debug UI: the null adapter a headless world gets, input capture, and the frame App opens and closes
add_engine_test(debug_ui_test
    debug_ui_test.cpp
)

if (ENABLE_DEBUG_UI)
    add_engine_test(imgui_debug_ui_test PRESENTATION
        imgui_debug_ui_test.cpp
    )
    # The SDL3 window with the debug UI showing: what a poll hands to each
    add_engine_test(sdl_window_test PRESENTATION
        sdl_window_test.cpp
    )
    # The GPU timings panel (debug builds only): its rolling history and what it shows with and without timestamps
    add_engine_test(gpu_timings_panel_test
        gpu_timings_panel_test.cpp
    )
    add_engine_test(system_stats_panel_test
        system_stats_panel_test.cpp
    )
endif ()

# KeyCode names and the KeyOverride singleton the Remote API presses keys through
add_engine_test(key_override_test
    key_override_test.cpp
)

# The shared headless EngineWorld fixture: deferred clicks, RunUntil's frame limit, Lookup
add_engine_test(engine_world_test
    engine_world_test.cpp
)

# Level loads give the same transforms and physics bodies deferred or undeferred, in any component order
add_engine_test(scene_load_order_test
    scene_load_order_test.cpp
)

# FindScene, ActivateScene and ReloadScene resolve the scene entity, not another entity carrying its tag
add_engine_test(scene_find_test
    scene_find_test.cpp
)

# JSON field parsers and Level loading of malformed component values
add_engine_test(json_loading_test
    json_loading_test.cpp
)

# CharacterBody: landing, walking and the position-only teleport rule, headless
add_engine_test(character_body_test
    character_body_test.cpp
)

# Character replay: restoring a character's state and stepping it alone for one Tick, as a Tick would
add_engine_test(character_replay_test
    character_replay_test.cpp
)

# Characters pushing dynamic bodies: strength, clamp and the replay rule
add_engine_test(character_push_test
    character_push_test.cpp
)

# Gravity on rigid bodies: a per-entity acceleration, live changes and removal
add_engine_test(body_gravity_test
    body_gravity_test.cpp
)

# Sound and music Assets: shared by path, loaded once by the audio module, and unloaded with the last pair naming them
add_engine_test(sound_asset_test
    sound_asset_test.cpp
)

# Texture Assets: one entity per path shared through Asset Role pairs, refcounted, with real sizes headless
add_engine_test(texture_asset_test
    texture_asset_test.cpp
)

# The drawing side of texture Assets: uploads by Asset and version, frees what is gone, and finds the albedo
# through RenderWith and IsA
add_engine_test(texture_draw_test
    texture_draw_test.cpp
)

# Mesh and animation-set Assets: shared through their Asset Roles, refcounted, with real bounds and clip metadata
# headless
add_engine_test(model_asset_test
    model_asset_test.cpp
)
target_compile_definitions(model_asset_test PRIVATE SANDBOX_MODELS_DIR="${CMAKE_SOURCE_DIR}/games/sandbox/assets/models")

# The drawing side of mesh and animation-set Assets: loads by Asset, frees what is gone, draws with the handle a
# pair's target maps to and the material's fields
add_engine_test(model_draw_test
    model_draw_test.cpp
)

# Material data: alpha_cutoff and the surface shader load from level JSON; a sprite atlas keeps its authored material
add_engine_test(material_data_test
    material_data_test.cpp
)

# A material's own surface shader as the Renderer reads it: flag bits, own textures, the manifest entry in the
# Frame's asset list, and the material block's packing
add_engine_test(surface_material_test
    surface_material_test.cpp
)

# Runtime Assets: an image or mesh made in code has no path, lives until its maker destroys it, and changes by
# writing its data and bumping its version
add_engine_test(runtime_asset_test
    runtime_asset_test.cpp
)

# Runtime Assets from scripts: an entity makes an image or mesh, writes its data, points a role at it and takes it along
# when it is destroyed
add_engine_test(runtime_asset_script_test
    runtime_asset_script_test.cpp
)

# The drawing side of runtime mesh Assets: uploads once, rewrites colors and UVs by version, frees what is gone, and
# draws every UseMesh user, translucent ones in the translucent pass
add_engine_test(runtime_mesh_draw_test
    runtime_mesh_draw_test.cpp
)

# A tilemap's baked grid: a runtime mesh Asset the tilemap owns, replaced on a re-bake, destroyed with the Tilemap,
# and streamed by writing its UVs and colors
add_engine_test(tilemap_mesh_test
    tilemap_mesh_test.cpp
)

# Settings: registered sections round-trip through a save slot, bad slots keep defaults, the audio section drives the
# mix, and the modal lists every section
add_engine_test(settings_test
    settings_test.cpp
)

# Audio backend: plays (C++ and script) and the synth reach it, and a headless world gets the null one
add_engine_test(audio_backend_test
    audio_backend_test.cpp
)

# The miniaudio backend with no device: levels, pitch, replays, streamed music and the synth, checked in the mix itself
add_engine_test(miniaudio_audio_test PRESENTATION
    miniaudio_audio_test.cpp
)

# Audio play options: min_gap drops repeats, pitch_spread jitters from a seedable stream that leaves RngState alone
add_engine_test(audio_play_options_test
    audio_play_options_test.cpp
)

# Line queue: a 3D line pushed from C++ or a script (DrawLine3D) is drawn in that frame's 3D pass, once, and never
# piles up
add_engine_test(line_queue_test
    line_queue_test.cpp
)

# Two physics worlds in one process: shared Jolt globals survive either teardown order; only a world with a Renderer installs
# the debug renderer
add_engine_test(two_physics_worlds_test
    two_physics_worlds_test.cpp
)

# Window: a headless world's clock, Canvas and asset root, WindowSettings applied, and the events raised after the poll
add_engine_test(window_test
    window_test.cpp
)

# Save slots: save:: functions round-trip through a temp-directory FileSaveStore, written atomically; a world with no
# backend set saves nowhere
add_engine_test(save_slots_test
    save_slots_test.cpp
)

# Save slot script globals, headless: WriteSave / ReadSave / HasSave / DeleteSave / ListSaves through the save backend
add_engine_test(save_script_test
    save_script_test.cpp
)

# File References: "@file:" strings resolve relative to their own file; missing files and cycles fail cleanly
add_engine_test(json_file_ref_test
    json_file_ref_test.cpp
)

# REST port: FLECS_REST_PORT overrides a world's given port unless the world is initialized to ignore it
add_engine_test(rest_port_override_test
    rest_port_override_test.cpp
)

# World logger: a world's named logger shares the default sinks; a world without one uses the default logger
add_engine_test(world_logger_test
    world_logger_test.cpp
)

# Fixed step: Ticks per Frame from the accumulator, the catch-up cap, A, B, A, B order, pause, run-once and alpha
add_engine_test(fixed_step_test
    fixed_step_test.cpp
)

# Role tags: which systems a Server, a Remote Client and a frozen one run, across a Scene switch
add_engine_test(network_role_test
    network_role_test.cpp
)

# The shared Transport checks (tests/support/transport_checks.hpp) on the in-memory Transport
add_engine_test(transport_test
    transport_test.cpp
)

# The same checks, and its own promises, on the GameNetworkingSockets Transport (ENABLE_NETWORKING_GNS).
if (TARGET engine_networking_gns)
    # WEBGPU_RUNTIME: this folder holds Dawn's Release abseil_dll.dll for other tests, and a Debug build here needs the
    # Release GameNetworkingSockets that goes with it (cmake/WebGpuRuntime.cmake).
    add_engine_test(gns_transport_test WEBGPU_RUNTIME gns_transport_test.cpp)
    # The library itself too, for the one check on how it was built (vcpkg-ports/gamenetworkingsockets).
    target_link_libraries(gns_transport_test PRIVATE game_framework::engine_networking_gns
        $<IF:$<TARGET_EXISTS:GameNetworkingSockets::shared>,GameNetworkingSockets::shared,GameNetworkingSockets::static>)
    if (WIN32)
        target_link_libraries(gns_transport_test PRIVATE ws2_32)
    endif ()
endif ()

# The same checks, and its own promises, on the WebRTC Transport (ENABLE_NETWORKING_WEBRTC).
if (TARGET engine_networking_webrtc)
    add_engine_test(webrtc_transport_test webrtc_transport_test.cpp)
    # The library itself too, for a raw peer that breaks the rules.
    target_link_libraries(webrtc_transport_test PRIVATE game_framework::engine_networking_webrtc
        LibDataChannel::LibDataChannel)
endif ()

# A seeded Network Conditioner repeats its run on every platform, and only its unreliable Lane loses
add_engine_test(network_conditioner_test
    network_conditioner_test.cpp
)

# Messages in whole worlds: the Local Client, handler order and timing, pause, and what registration refuses
add_engine_test(messages_test
    messages_test.cpp
)

# Sessions in whole worlds, through the public test library alone: join and chat, refusals, the limit, pause
add_engine_test(session_test
    session_test.cpp
)
target_link_libraries(session_test PRIVATE game_framework::networking_testing)

# Every way a Session ends, on both sides: leaving, kicks, silence, loss, a bad Message, closing and Level changes
add_engine_test(session_end_test
    session_end_test.cpp
)
target_link_libraries(session_end_test PRIVATE game_framework::networking_testing)

# Replicated entities in whole worlds: spawns, movement, destruction and Message targets, as Remote Clients show them
add_engine_test(replication_test
    replication_test.cpp
)
target_link_libraries(replication_test PRIVATE game_framework::networking_testing)

# Parents and entity fields between replicated entities
add_engine_test(replication_links_test
    replication_links_test.cpp
)
target_link_libraries(replication_links_test PRIVATE game_framework::networking_testing)

# Hidden entities and owner-only components, with every byte a Client is sent
add_engine_test(replication_visibility_test
    replication_visibility_test.cpp
)
target_link_libraries(replication_visibility_test PRIVATE game_framework::networking_testing)

add_engine_test(interpolation_test
    interpolation_test.cpp
)
target_link_libraries(interpolation_test PRIVATE game_framework::networking_testing)

# A Full Sync over a slow link, and what it does to updates meanwhile
add_engine_test(pacing_test
    pacing_test.cpp
)
target_link_libraries(pacing_test PRIVATE game_framework::networking_testing)

# One Message's bytes in both encodings: round trips, a fixed layout, and cut short, damaged and hostile input
add_engine_test(message_codec_test
    message_codec_test.cpp
)

# Game-defined collision layers: the registry (built-ins, next bit, re-registering, the 32-layer cap, names), bodies
# and characters on game layers by name in level JSON, unknown names, raycasts, serialization, script lookups
add_engine_test(collision_layers_test
    collision_layers_test.cpp
)

# Raycast queries: closest hit and normal, sorted RaycastAll, layer masks, ignore lists, degenerate rays, inner bodies
add_engine_test(physics_raycast_test
    physics_raycast_test.cpp
)

# Mesh colliders: built from the model's mesh Asset, so a ray hits its triangles where the file puts them
add_engine_test(physics_mesh_collider_test
    physics_mesh_collider_test.cpp
)

# Shape queries: sphere and capsule casts (nearest hit, radius, height, start inside), sphere/capsule/box overlaps,
# layer masks, ignore lists, degenerate shapes, character inner bodies
add_engine_test(physics_shape_query_test
    physics_shape_query_test.cpp
)

# Raycast debug drawing: a hit's ray, hit marker and normal, a miss, RaycastAll's hits, persistence, disabled
add_engine_test(physics_ray_debug_test
    physics_ray_debug_test.cpp
)

# Physics query script bindings, headless: Raycast, RaycastFilter (ignore, layer mask), RaycastAll's array of hits,
# SphereCast / CapsuleCast and the Overlap* arrays of entities
add_engine_test(raycast_script_test
    raycast_script_test.cpp
)

# A scene activated in a module constructor loads at the root scope, and the world closes with it active (#316)
add_engine_test(scene_load_scope_test
    scene_load_scope_test.cpp
)

# Camera loader: projection names from the reflected constants, a warning on an unknown one
add_engine_test(camera_loader_test
    camera_loader_test.cpp
)

# Follow camera: exact and smoothed (frame-rate independent) tracking of a relationship target, bounds, pausing
add_engine_test(camera_follow_test
    camera_follow_test.cpp
)

# Script constants for reflected enums (Projection_*, Motion_*, PathFollowMode_*, TextAlign_*, StackDirection_*) and
# the RigidBody fields reflected with them
add_engine_test(enum_constants_script_test
    enum_constants_script_test.cpp
)

# Calling a named script function from C++ (IScriptInstance::CallFunction): arguments, script state, overloads, an
# undefined function, an exception's message and line, and the function list with its parameter kinds
add_engine_test(script_call_function_test
    script_call_function_test.cpp
)

# EventHost: handlers checked against an event table, two scripts on one table, the call queue refusing calls made
# outside a handler, After() timers, and a throwing handler disabling only its own script
add_engine_test(script_event_host_test
    script_event_host_test.cpp
)

# Script lifecycle, headless: `self` is the host, a script that throws is disabled (OnDestroy skipped), and a string
# constant with quotes and backslashes compiles
add_engine_test(script_lifecycle_test
    script_lifecycle_test.cpp
)

# RigidBody / CollisionShape set after the body exists: motion type, mass and layer update in place, a static body
# turned dynamic or a new shape recreates it, and a repeated set changes nothing
add_engine_test(rigid_body_update_test
    rigid_body_update_test.cpp
)

# Blackboard without the AI module: a level authors one and a script reads and writes it
add_engine_test(blackboard_test
    blackboard_test.cpp
)

# A parent's Transform set with nothing moved costs no per-descendant sets or body pushes
add_engine_test(transform_cascade_test
    transform_cascade_test.cpp
)

# System stats sampling: per-frame deltas, the rolling window, severity, world totals' first-sample seeding, and
# telemetry recorded with no panel open
add_engine_test(system_stats_test
    system_stats_test.cpp
)

# collision_mask on RigidBody and CharacterBody: the symmetric rule between bodies, floors and characters
add_engine_test(collision_mask_test
    collision_mask_test.cpp
)

# Contact events from Jolt's job threads: hundreds of bodies landing together, every event intact and in pair order
add_engine_test(contact_events_test
    contact_events_test.cpp
)

# UIAnchor: anchored placement against the parent rect or canvas, pivot default, offset sign, Stack interplay
add_engine_test(ui_anchor_test
    ui_anchor_test.cpp
)

# Badge preset: corner placement against the parent, blackboard-bound text, JSON authoring
add_engine_test(ui_badge_test
    ui_badge_test.cpp
)

# UICapture: a UI-owned pointer click, drag or modal is withheld from gameplay by InputPoll
add_engine_test(ui_pointer_capture_test
    ui_pointer_capture_test.cpp
)

# InputSample -> InputState, and the CursorLock request and report through the window poll
add_engine_test(input_sample_test
    input_sample_test.cpp
)

# UICapture.keyboard: a focused text field takes the keyboard from gameplay but still edits from RawInput
add_engine_test(ui_keyboard_capture_test
    ui_keyboard_capture_test.cpp
)

# A dialog resolved from a system hands its node handlers entities in that system's world
add_engine_test(dialog_stage_test
    dialog_stage_test.cpp
)

# Widget on_change / on_submit: each gets its own widget, whose world is the calling system's stage
add_engine_test(ui_widget_callbacks_test
    ui_widget_callbacks_test.cpp
)

# A system-spawned entity and its children have composed WorldTransforms before PreStore, paused or not;
# propagation keeps non-Pausable movers (DialogTween) visible while paused
add_engine_test(transform_first_frame_test
    transform_first_frame_test.cpp
)

# Opaque std containers: vector, deque, list, set and map serialize through Flecs; the writable ones load from JSON
add_engine_test(opaque_containers_test
    opaque_containers_test.cpp
)

# WorldTransform stores a quaternion orientation derived from Transform's Euler angles; the matrix and the
# parented extraction agree with it
add_engine_test(world_transform_orientation_test
    world_transform_orientation_test.cpp
)

# UI siblings paint and stack in the order they were made: UIRect brings flecs::OrderedChildren (#264)
add_engine_test(ui_child_order_test
    ui_child_order_test.cpp
)

# Dawn creates an instance, and the exe runs from its build folder with no missing DLL
add_engine_test(webgpu_instance_test PRESENTATION WEBGPU_RUNTIME
    webgpu_instance_test.cpp
)
# GPU time per pass on Dawn's Null device: read back Frames later, never more than 3 in flight
add_engine_test(gpu_timer_test PRESENTATION WEBGPU_RUNTIME
    gpu_timer_test.cpp
)
# The shader manifest on the Null device: every entry compiles in every combination on the fixed layouts within
# core limits; a broken shader names its file:line; the magenta fallback builds
add_engine_test(surface_shaders_test PRESENTATION WEBGPU_RUNTIME
    surface_shaders_test.cpp
)
target_compile_definitions(surface_shaders_test PRIVATE
    ENGINE_WGSL_DIR="${CMAKE_SOURCE_DIR}/assets/shaders/wgsl"
    ENGINE_GAMES_DIR="${CMAKE_SOURCE_DIR}/games"
    ENGINE_TEST_SHADERS_DIR="${CMAKE_SOURCE_DIR}/tests/scene_equivalence/shaders")
# The SDL3 window's input: SDL events as the InputSample a Frame reads
add_engine_test(sdl_input_test PRESENTATION
    sdl_input_test.cpp
)

# The AI files a level names load from the AssetRoot
add_engine_test(ai_asset_paths_test
    ai_asset_paths_test.cpp
)

# The engine's folders form layers: a loop between them fails, naming the includes that close it
add_engine_test(engine_folders_test
    engine_folders_test.cpp
)
target_compile_definitions(engine_folders_test PRIVATE
    ENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src/engine"
    ENGINE_GAMES_DIR="${CMAKE_SOURCE_DIR}/games")

# Each module imports alone into a bare flecs::world: the scene and pipeline types it uses are its own to register
add_engine_test(bare_world_import_test
    bare_world_import_test.cpp
)
