// What a camera has out of focus (CameraFocus in components/camera.h)

// How large a point that far from the camera is seen, as a radius in pixels: below 0 nearer than what is in focus,
// above 0 behind it. `lens`: the distance in focus, and the radius of what is infinitely far (0: all is sharp).
float blurRadius(vec2 lens, float away) { return lens.y * clamp((away - lens.x) / max(away, 1e-4), -1.0, 1.0); }
