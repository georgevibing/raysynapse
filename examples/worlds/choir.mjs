// The procession moves from the vestibule to the instrument and back in 18 seconds.
export function camera(t, aspect = 16 / 9) {
    const a = (t % 18) * Math.PI / 9;
    const c = Math.cos(a);
    const s = Math.sin(a);
    const dolly = (1 - c) / 2;
    const crane = dolly ** 2;
    const narrow = Math.min(1, Math.max(0, (1.72 - aspect) / 1.05));
    return {
        eye: [
            (2.78 * c - 0.56 * s - 0.89 * crane) * (1 - 0.23 * narrow * crane),
            0.61 + 2.19 * dolly + 1.06 * crane - 0.46 * s,
            44.86 - 23.12 * dolly - 0.63 * s - 1.22 * crane + 0.69 * narrow * crane,
        ],
        target: [-8.85 * (1 - narrow) * (1 - dolly) ** 2 - 0.39 * crane * narrow, 5.29 - 1.53 * dolly, 12],
        fov: 51.2 + 4.12 * crane + 17 * narrow,
        speed: 4.25,
    };
}

// Two alternative lenses for recording. Time still controls the water and instrument.
export function shot(t, aspect = 16 / 9, variant = 1) {
    const a = (t % 18) * Math.PI / 9;
    const narrow = Math.min(1, Math.max(0, (1.72 - aspect) / 1.05));
    const orbit = 0.83 * Math.sin(a - 0.21);
    if (variant === 2) {
        return {
            eye: [2.79 + 0.63 * Math.sin(a), 0.88 + 0.21 * Math.cos(a), 24 + 3.2 * Math.sin(a)],
            target: [0, 2.48, 12],
            fov: 47 + 28 * narrow,
            speed: 4.25,
        };
    }
    return {
        eye: [6 * Math.sin(orbit), 3.02 - 1.32 * Math.sin(a), 12 + 6 * Math.cos(orbit)],
        target: [0, 3.19, 12],
        fov: 56 + 34 * narrow,
        speed: 4.25,
    };
}
