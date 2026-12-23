// Draw the clear coat comparison with an installed Unreal Engine 5.9:
//   node coat-unreal.mjs <Unreal folder> <folder of coat-scene.mjs> [--legacy]
// It makes an empty project in <folder>/unreal, runs coat-unreal.py in the editor without a window
// and leaves unreal-<shot>.f32, or legacy-<shot>.f32. A new Unreal project uses
// Substrate, which returns the light that a rough metal loses. --legacy turns that off.
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const [engine, scene] = process.argv.slice(2).map((path) => resolve(path));
const legacy = process.argv.includes('--legacy'), name = legacy ? 'legacy' : 'unreal';
const editor = join(engine, 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe');
if (!existsSync(editor)) throw Error(`There is no Unreal editor at ${editor}.`);
if (!existsSync(join(scene, 'scene.json'))) throw Error(`Run coat-scene.mjs ${scene} first.`);

const project = join(scene, name);
mkdirSync(join(project, 'Config'), { recursive: true });
writeFileSync(join(project, 'Coat.uproject'), JSON.stringify({
  FileVersion: 3, Plugins: [{ Name: 'PythonScriptPlugin', Enabled: true }],
}, null, 2));
writeFileSync(join(project, 'Config/DefaultEngine.ini'), `[/Script/Engine.RendererSettings]
r.AllowStaticLighting=False
r.Substrate=${legacy ? 'False' : 'True'}
r.DynamicGlobalIlluminationMethod=0
r.ReflectionMethod=0
r.ClearCoatNormal=True

[/Script/WindowsTargetPlatform.WindowsTargetSettings]
DefaultGraphicsRHI=DefaultGraphicsRHI_DX12
-D3D12TargetedShaderFormats=PCD3D_SM5
+D3D12TargetedShaderFormats=PCD3D_SM6
`);
// COAT_JOBS limits the shader compiler, which otherwise takes half the processor.
const jobs = Number(process.env.COAT_JOBS ?? 0), { availableParallelism } = await import('node:os');
const spare = availableParallelism() - jobs;
const run = spawnSync(editor, [
  join(project, 'Coat.uproject'), '-unattended', '-nosplash', '-nosound', '-RenderOffscreen', '-stdout', '-FullStdOutLogOutput',
  ...(jobs ? [`-ini:Engine:[DevOptions.Shaders]:NumUnusedShaderCompilingThreads=${spare},[DevOptions.Shaders]:PercentageUnusedShaderCompilingThreads=${Math.floor(100 * spare / availableParallelism())}`] : []),
  // -ExecutePythonScript would close the editor before it draws. The script closes it when it is done.
  `-ExecCmds=py ${fileURLToPath(new URL('coat-unreal.py', import.meta.url)).replaceAll('\\', '/')}`,
], { env: { ...process.env, COAT_SCENE: scene, COAT_NAME: name }, maxBuffer: 1 << 28, encoding: 'utf8' });
writeFileSync(join(scene, `${name}.log`), run.stdout ?? '');
for (const shot of ['sun', 'studio', 'panelsun', 'panelstudio'])
  if (!existsSync(join(scene, `${name}-${shot}.f32`))) throw Error(`Unreal did not draw the ${shot} shot. Read ${name}.log.`);
