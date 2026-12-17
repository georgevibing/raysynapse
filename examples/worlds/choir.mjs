// Smooth 18 s dolly through the nave, metres and vertical degrees.
export function camera(t, aspect = 16 / 9) {
    const a = (t % 18) * Math.PI / 9;
    const c = Math.cos(a);
    const s = Math.sin(a);
    return {
        eye: [2.78 * c, 0.61 + 0.2 * (1 - c) + 0.11 * s, 44.86 - 10.74 * s],
        target: [-3.88 * c, 3.18 + 0.13 * c + 0.47 * s, 26.22 - 10.74 * s],
        fov: 51.2 + Math.max(0, 1.77 - aspect) * 9.3,
        speed: 4.25,
    };
}
