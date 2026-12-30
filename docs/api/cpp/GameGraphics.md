<!-- Written by tools/generate_api_docs.py from src/engine/gameGraphics.h, src/foundation/pictureLook.h: edit the comments there, not this file. -->

# GameGraphics

Declared in `engine/gameGraphics.h`.

The game API for how the scene looks: its sky color, fog and ambient light, and the graphics settings (render scale, antialiasing, upscaling, ambient occlusion, reflections, levels of detail), reached from C++ as engine.graphics(). In Lua these are functions of the `engine` table.

The sky, fog and ambient light live in the scene (its Skybox component); the settings are the player's and stay when the scene changes.

### `setSkyColor`, `skyColor`

The color the image is cleared to, behind the skybox panorama (black until set). It lives in the scene, on the first Skybox component (setSkyColor adds an entity named "Sky" with one when there is none), so scene files keep it and the editor shows it.

```cpp
void setSkyColor(const glm::vec3 &color);
glm::vec3 skyColor();
```

### `setFog`, `fog`

Fog and ambient light of the scene, kept in the same Skybox component as the sky color (so a scene file keeps them, and the editor's Skybox panel edits them). setFog replaces all of the fog's settings; to change one, start from fog(). With `matchSky` the fog takes the sky color, so distant things fade into the sky.

```cpp
void setFog(const Fog &fog);
Fog fog();
```

### `setVolumetricFog`, `volumetricFog`, `setVolumetricFogQuality`, `volumetricFogQuality`

Fog that the lights show in, shadows and all (see VolumetricFog in components/skybox.h), kept in the same Skybox. Whether it is drawn, and how finely, is the player's: Medium by default.

```cpp
void setVolumetricFog(const VolumetricFog &fog);
VolumetricFog volumetricFog();
void setVolumetricFogQuality(VolumetricFogQuality quality);
VolumetricFogQuality volumetricFogQuality();
```

### `setExposure`, `exposure`, `setColorGrading`, `colorGrading`

How bright the scene's light is shown, automatic or not, and the colors of the finished picture (see foundation/pictureLook.h), kept in the same Skybox. Each setter replaces all of its settings; to change one, start from what the getter gives. The values are clamped. An area with its own is shown with that instead, while the player is in it.

```cpp
void setExposure(const Exposure &exposure);
Exposure exposure();
void setColorGrading(const ColorGrading &grading);
ColorGrading colorGrading();
```

### `setScreenEffect`, `screenEffect`

What happens to the player, shown on the whole picture but the UI: little health, a death, a poison. Each has a name, and those there are show together, over the color grading of the scene and of the areas and not in its place. `effect` is all of that one (what is as in ColorGrading() changes nothing, and ColorGrading() takes it away), coming in over that many seconds from what is shown of it now; real ones, whatever the time scale, but not while the game is paused or waiting for a teleport's area. Asked again for what is already on its way, it goes on. They are not kept in the scene file, and another scene in place of the open ones ends them all.

```cpp
void setScreenEffect(const std::string &name, const ColorGrading &effect, float seconds = 0.0f);
ColorGrading screenEffect(const std::string &name) const; // what was asked for; ColorGrading() if there is none
```

### `setAmbient`, `ambientColor`, `ambientIntensity`

Light added to everything lit, from nowhere: color times intensity (0 adds nothing). Lights have no ambient of their own; this and the sky's image-based lighting (setEnvironmentIntensity) are the fill.

```cpp
void setAmbient(const glm::vec3 &color, float intensity);
glm::vec3 ambientColor();
float ambientIntensity();
```

### `setEnvironmentIntensity`, `environmentIntensity`

How strongly the sky lights the scene (the Skybox's image-based lighting: diffuse light and reflections from the panorama, or evenly from the sky color without one); 1 by default, 0 turns it off

```cpp
void setEnvironmentIntensity(float intensity);
float environmentIntensity();
```

### `setMaxDecals`, `maxDecals`

Past this many (256 by default, 1024 at most) the oldest goes when one is added; 0 turns them off

```cpp
void setMaxDecals(int count);
int maxDecals();
```

### `setRenderScale`, `renderScale`

The 3D scene is drawn at the framebuffer's pixels times this scale (0.5 to 2, clamped; 1 by default) and stretched onto the window with linear filtering: below 1 is faster, above 1 sharper (supersampling). The editor and the game UI keep drawing at the framebuffer's own size.

```cpp
void setRenderScale(float scale);
float renderScale();
```

### `renderResolution`

The scene's size in pixels now: the framebuffer's times the render scale (the current one, see dynamic resolution)

```cpp
glm::ivec2 renderResolution();
```

### `setDynamicResolution`, `dynamicResolution`, `currentRenderScale`

Dynamic resolution (graphicsSettings.h, rendering/dynamicResolution.h), off by default: while on, the scene is drawn below the render scale (never above it) when the GPU cannot keep up with settings.targetFps, down to settings.minScale, and goes back up when there is room. The settings are clamped. Deterministic runs keep the render scale whatever the settings say. currentRenderScale() is what it is drawn at now (renderScale() without it).

```cpp
void setDynamicResolution(const DynamicResolutionSettings &settings);
DynamicResolutionSettings dynamicResolution() const;
float currentRenderScale();
```

### `setMsaa`, `msaa`

Antialiasing and upscaling (graphicsSettings.h). Defaults: MSAA 2x on, FXAA off, FSR off. MSAA samples: 0 (off), 2, 4 or 8; other numbers snap down (1 and below are off). A GPU without that count gives the next one up it has, or its most: every GPU has 4, a few have no 2. Changing it remakes the scene targets; msaa() is what is in use. The scene's size (renderResolution) is not affected, and neither are shadow maps (single-sample). Cut-out edges (alpha-mask materials, custom shaders that call cutBelow) are smoothed with alpha-to-coverage while it is on.

```cpp
void setMsaa(int samples);
int msaa();
```

### `setFxaa`, `fxaa`

FXAA 3.11 on the tone mapped image, before the upscale and the final composite

```cpp
void setFxaa(bool enabled);
bool fxaa();
```

### `setTaa`, `taa`

Temporal antialiasing (see rendering/taa.h): smooths over time, so it also calms what shimmers, which MSAA does not, at the cost of a little sharpness (see setTaaSharpness). Off by default; on top of whatever MSAA and FXAA do (with it, MSAA can be off).

```cpp
void setTaa(bool enabled);
bool taa();
```

### `setTaaSharpness`, `taaSharpness`

How much the picture is sharpened while TAA is on, 0 (not at all) to 1; 0.5 by default. FSR, when it upscales, sharpens instead (setFsrSharpness).

```cpp
void setTaaSharpness(float amount);
float taaSharpness();
```

### `setFsr`, `fsr`

AMD FSR 1 (EASU upscale, RCAS sharpening) in place of the linear stretch while the render scale is below 1; at 1 or above it does nothing

```cpp
void setFsr(bool enabled);
bool fsr();
```

### `setFsrSharpness`, `fsrSharpness`

RCAS sharpness in stops, 0 (sharpest) to 2, clamped; AMD's default is 0.2

```cpp
void setFsrSharpness(float stops);
float fsrSharpness();
```

### `configure`

The game's antialiasing and upscaling defaults, as project.json's "graphics" describes them (see engine/project.h). Call it before initialize() or later (in setup); what the player chose in the pause menu still comes after. Ignored by deterministic runs, which keep the defaults.

```cpp
void configure(const AntialiasingSettings &config);
```

### `setSsao`, `ssao`, `setSsaoSettings`, `ssaoSettings`

Ambient occlusion (SSAO or GTAO, SsaoSettings::method): contact shadows in the ambient light where objects meet and in creases (never in direct lights or emission). On by default. setSsaoSettings clamps radius (0.05 to 10 world units) and intensity (0 to 4; 0 is off); the scene's Skybox keeps radius and intensity (they come back from ssaoSettings), so a level carries its own, and setSsaoSettings writes them into the scene's Skybox when there is one.

```cpp
void setSsao(bool enabled);
bool ssao();
void setSsaoSettings(const SsaoSettings &settings);
SsaoSettings ssaoSettings();
```

### `setSsr`, `ssr`, `ssrActive`, `setSsrSettings`, `ssrSettings`

Screen-space reflections (see rendering/ssr.h): glossy surfaces reflect what is on the screen instead of only the sky and baked probes. SSR runs only when the scene's Skybox enables it AND the player setting allows it (a scene without a Skybox has none). setSsr sets only the player setting (default on) and never modifies the scene's Skybox; ssrActive reports whether SSR is effectively on for the current scene. The quality and the half resolution are the player's too, the same in every scene; the other settings are the scene's, and setSsrSettings writes them into its Skybox when there is one.

```cpp
void setSsr(bool enabled);
bool ssr();
bool ssrActive();
void setSsrSettings(const SsrSettings &settings);
SsrSettings ssrSettings();
```

### `setShadowQuality`, `shadowQuality`

How detailed the shadows of the sun and of the lamps are: the player's setting, Medium by default. Low is for weak graphics cards: softer, coarser edges. High takes four times the video memory of Medium.

```cpp
void setShadowQuality(ShadowQuality quality);
ShadowQuality shadowQuality();
```

### `setBrightness`, `brightness`

How bright the finished 3D picture is shown, for the player's display and room: 0.5 to 1.5, clamped, 1 by default. Black and white stay what they are; above 1, what is dark is easier to see. The game's UI is not changed. A scene's own light and mood are setExposure and setColorGrading. It costs nothing at 1.

```cpp
void setBrightness(float brightness);
float brightness();
```

### `setFrameLimit`, `frameLimit`

The most frames drawn in a second, 0 (the default) for as many as the machine and VSync give: less heat, noise and battery. From 20 to 1000; any other number is 0. Benchmarks and deterministic runs ignore it.

```cpp
void setFrameLimit(int framesPerSecond);
int frameLimit();
```

### `setDepthOfField`, `depthOfField`

Whether what a camera has out of focus is blurred (GameCamera::setFocus, the views of a cutscene, a Camera's `focus`): the player's setting, on by default. It costs nothing while all is in focus.

```cpp
void setDepthOfField(bool enabled);
bool depthOfField();
```

### `setGrassDensity`, `grassDensity`

How much of the grass (Grass) is drawn, 0 to 1: the player's setting, 1 by default, all that was painted. With less the blades that stay are a little wider; 0 draws none, and costs nothing.

```cpp
void setGrassDensity(float density);
float grassDensity();
```

### `setLodBias`, `lodBias`

Levels of detail: models far enough that a simplified version of their mesh differs from the original by under about a pixel are drawn with it (Mesh::lodCount, Model::lod). The bias scales that pixel: 1 by default, above 1 takes coarser versions sooner (faster, less exact), below 1 later, 0 turns them off. Clamped to 0..8.

```cpp
void setLodBias(float bias);
float lodBias();
```

### `setLodLevels`, `lodLevels`

How many simplified versions the engine makes of each model, at most: 0 (none) to 7, the default. Fewer take less memory, and the change from one to the next is larger. The models already there get theirs again over the next frames, which costs a few milliseconds each: a choice of the game (project.json's graphics.lodLevels), not of the moment.

```cpp
void setLodLevels(int levels);
int lodLevels();
```

### `setImpostors`, `impostors`

Impostors: detailed models that are small on the screen are drawn as a picture of themselves on one quad (Model::impostor; see systems/render/impostors.h), which costs next to nothing however many there are. The LOD bias scales how small. On by default; off draws their meshes, to compare.

```cpp
void setImpostors(bool enabled);
bool impostors();
```

### `setImpostorFade`, `impostorFade`

How a model and its impostor change places, over half a second: the player's setting. Dither, the default, shows one of the two at each pixel, so it is never drawn twice over itself; its grain is finest with TAA. Alpha blends them, smoother and slower. None changes at once.

```cpp
void setImpostorFade(ImpostorFade fade);
ImpostorFade impostorFade();
```

### `setOcclusionCulling`, `occlusionCulling`

Occlusion culling: models hidden behind large opaque ones (walls, floors, big props: Model::occluder) are not drawn by the camera's passes, which saves the most in interiors. Never changes the picture (only models that are fully behind something are skipped; shadows are not affected). On by default; off draws everything the camera could see, to compare. RenderSystem::occlusionStats has what it did in the last frame.

```cpp
void setOcclusionCulling(bool enabled);
bool occlusionCulling();
```

## Exposure

How bright the scene's light is shown. It is told in stops: 1 more is twice as bright, 1 less half. Automatic, it follows what is seen as eyes do: a dark cave slowly brightens, and coming out of it the day dazzles for a moment. Trails, and particles that are neither `lit` nor `glow`, are not affected: their colors are the screen's.

```cpp
bool automatic = false;
float compensation = 0.0f; // stops added always, automatic or not
float minimum = -2.0f; // automatic: the most it darkens a bright place, in stops...
float maximum = 2.0f; // ...and brightens a dark one: the lower, the darker the dark stays
float toBright = 3.0f; // how fast it gets used to more light, per second (about 1/toBright seconds)...
float toDark = 1.0f; // ...and to less, which takes eyes longer
// The same with every value within what can be shown
Exposure clamped() const;
```

## ColorGrading

The colors of the finished picture: the scene, its bloom and its particles, not the game's UI

```cpp
float saturation = 1.0f; // 0 is black and white
float contrast = 1.0f; // around the middle gray
float temperature = 0.0f; // -1 cold (blue) to 1 warm (orange)
float tint = 0.0f; // -1 green to 1 magenta
glm::vec3 shadows{1.0f}; // what the dark, the middle and the bright parts are multiplied by
glm::vec3 midtones{1.0f};
glm::vec3 highlights{1.0f};
float vignette = 0.0f; // the corners, and what is near them, go to `vignetteColor`: 1 all the way
glm::vec3 vignetteColor{0.0f}; // as the screen shows it
// The same with every value within what can be shown
ColorGrading clamped() const;
```
