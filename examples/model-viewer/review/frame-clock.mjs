export async function controlFrameClock(page) {
  // Leave UI and browser paints on the real clock. Only advance stepFrame on demand.
  await page.addInitScript(() => {
    const next = requestAnimationFrame.bind(window);
    let held = null, tick = 0;
    window.requestAnimationFrame = callback => {
      if (callback.name !== 'stepFrame') return next(callback);
      if (held) throw Error('Two viewer frames scheduled');
      held = callback;
      return 2147483000;
    };
    window.advanceTake = async count => {
      let advanced = 0;
      while (advanced < count && held) {
        const callback = held;
        held = null;
        callback(1000 + tick++ * 1000 / 60);
        ++advanced;
      }
      await new Promise(resolve => next(() => next(resolve)));
      return { advanced, playing: Boolean(held) };
    };
  });
}
