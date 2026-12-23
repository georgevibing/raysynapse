// Draw a comparison scene with an installed Unreal Engine 5.9. It makes an empty project in
// <scene>/<name>, runs `script` in the editor without a window and waits for <name>-<shot>.f32.
// UNREAL_JOBS limits the shader compiler, which otherwise takes half the processor.
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { availableParallelism } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export function draw(engineFolder, sceneFolder, { script, name, shots, settings }) {
  const engine = resolve(engineFolder), scene = resolve(sceneFolder);
  const editor = join(engine, 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe');
  if (!existsSync(editor)) throw Error(`There is no Unreal editor at ${editor}.`);
  if (!existsSync(join(scene, 'scene.json'))) throw Error(`There is no scene.json in ${scene}. Make the scene first.`);
  const project = join(scene, name), file = join(project, 'Reference.uproject');
  mkdirSync(join(project, 'Config'), { recursive: true });
  writeFileSync(file, JSON.stringify({ FileVersion: 3, Plugins: [{ Name: 'PythonScriptPlugin', Enabled: true }] }, null, 2));
  writeFileSync(join(project, 'Config/DefaultEngine.ini'), `[/Script/Engine.RendererSettings]
r.AllowStaticLighting=False
r.DynamicGlobalIlluminationMethod=0
r.ReflectionMethod=0
${settings.join('\n')}

[/Script/WindowsTargetPlatform.WindowsTargetSettings]
DefaultGraphicsRHI=DefaultGraphicsRHI_DX12
-D3D12TargetedShaderFormats=PCD3D_SM5
+D3D12TargetedShaderFormats=PCD3D_SM6
`);
  const jobs = Number(process.env.UNREAL_JOBS ?? 0), spare = availableParallelism() - jobs;
  const run = spawnSync(editor, [
    file, '-unattended', '-nosplash', '-nosound', '-RenderOffscreen', '-stdout', '-FullStdOutLogOutput',
    ...(jobs ? [`-ini:Engine:[DevOptions.Shaders]:NumUnusedShaderCompilingThreads=${spare},[DevOptions.Shaders]:PercentageUnusedShaderCompilingThreads=${Math.floor(100 * spare / availableParallelism())}`] : []),
    // -ExecutePythonScript would close the editor before it draws. The script closes it when it is done.
    `-ExecCmds=py ${fileURLToPath(new URL(script, import.meta.url)).replaceAll('\\', '/')}`,
  ], { env: { ...process.env, REFERENCE_SCENE: scene, REFERENCE_NAME: name }, maxBuffer: 1 << 28, encoding: 'utf8' });
  writeFileSync(join(scene, `${name}.log`), run.stdout ?? '');
  for (const shot of shots)
    if (!existsSync(join(scene, `${name}-${shot}.f32`))) throw Error(`Unreal did not draw the ${shot} shot. Read ${name}.log.`);
}
