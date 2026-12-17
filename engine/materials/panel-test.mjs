import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';

// Takes an existing Playwright page displaying the studio after shot zero.
// Exercises the real dev adapter and checks its effect on the canvas.
export async function checkMaterialPanel(page) {
  await page.setViewportSize({ width: 1100, height: 980 });
  await page.evaluate(async () => {
    await window.draw(0);
    window.surfacePanel ??= window.MaterialPanel.mount(document.body, window.Module, () =>
      window.draw(0),
    );
  });
  const button = (name) => page.getByRole('button', { name, exact: true });
  const number = (name) => page.getByRole('spinbutton', { name: `${name} value`, exact: true });
  const canvas = page.locator('#proof');
  const capture = async () => {
    await page.evaluate(async () => {
      await new Promise(requestAnimationFrame);
      await window.draw(0);
    });
    return canvas.screenshot();
  };
  const numeric = async (label, value) => {
    await number(label).fill(value);
    await number(label).press('Enter');
  };
  const initial = await capture();
  assert(await number('Brush angle (rad)').isDisabled(), 'Angle needs a nonzero anisotropy');
  assert(await number('Normal strength').isDisabled(), 'Missing normal map');
  const strength = page.getByRole('slider', { name: 'Anisotropy', exact: true });
  const rect = await strength.boundingBox();
  await page.mouse.move(rect.x + 5, rect.y + rect.height / 2);
  await page.mouse.down();
  await page.mouse.move(rect.x + rect.width * 0.8, rect.y + rect.height / 2, { steps: 5 });
  await page.mouse.up();
  assert(await number('Brush angle (rad)').isEnabled(), 'Enable brush rotation');
  await strength.press('Control+z');
  assert(await number('Brush angle (rad)').isDisabled(), 'Undo one whole drag');
  assert(await button('Undo').isDisabled(), 'Single undo entry');
  const original = await number('Red').inputValue();
  const red = original === '1' ? '0.12' : '1';
  await numeric('Red', red);
  assert.equal(await number('Red').inputValue(), red);
  const changed = await capture();
  assert(!initial.equals(changed), 'Base colour must change the player image');
  await button('Show original').click();
  assert(await number('Red').isDisabled());
  assert(initial.equals(await capture()), 'Comparison restores the original result');
  await button('Show edits').click();
  assert(changed.equals(await capture()), 'Leave comparison without losing the edit');
  await button('Undo').click();
  assert.equal(await number('Red').inputValue(), original);
  await button('Redo').click();
  const [download] = await Promise.all([
    page.waitForEvent('download'),
    button('Export JSON').click(),
  ]);
  await button('Reset all').click();
  const picker = page.locator('input[type=file]');
  await picker.setInputFiles({
    name: 'invalid.json',
    mimeType: 'application/json',
    buffer: Buffer.from('{}'),
  });
  await page.locator('output.alert').waitFor();
  assert.equal(await number('Red').inputValue(), original);
  await picker.setInputFiles(await download.path());
  await page.getByText('Library loaded.', { exact: false }).waitFor();
  assert.equal(await number('Red').inputValue(), red);
  const invalid = JSON.parse(await readFile(await download.path(), 'utf8'));
  const slots = Object.values(invalid.materials);
  slots[0].base[0] = Number(original);
  slots[1].albedo = 'MissingMap';
  await picker.setInputFiles({
    name: 'wrong-texture.json',
    mimeType: 'application/json',
    buffer: Buffer.from(JSON.stringify(invalid)),
  });
  await page.getByText('Missing texture: MissingMap').waitFor();
  assert(changed.equals(await capture()), 'Failed map import left all materials intact');
  await button('Restore').click();
  assert(initial.equals(await capture()), 'Restore material');
  await page.getByText('Texture maps', { exact: true }).click();
  const map = page.getByRole('combobox', { name: 'Base colour (sRGB)', exact: true });
  assert.equal(await map.inputValue(), 'Ink');
  assert.equal(
    await page.locator('option[value=flat], option[value=white]').count(),
    0,
    'Hide device fallbacks',
  );
  const normal = page.getByRole('combobox', { name: 'Normal', exact: true });
  assert.equal(await normal.locator('option[value=Ink]').count(), 0, 'No sRGB normal maps');
  await map.selectOption({ value: '' });
  assert(!initial.equals(await capture()), 'Rebinding must remove the ink stripe');
  await button('Undo').click();
  assert(initial.equals(await capture()), 'Undo must restore the texture binding');
  await page.evaluate(() => {
    window.surfacePanel.dispose();
    delete window.surfacePanel;
  });
  assert.equal(await page.locator('[data-material-editor]').count(), 0);
}
