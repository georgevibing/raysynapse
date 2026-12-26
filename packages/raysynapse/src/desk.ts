// The options of a call and the results of one, as structs in a small module. See native/desk.hpp.
import { fill, readLayout, replace, viewOf, type Enums, type Layout, type Source } from './options.js';
import type { Memory, Runtime } from './wasm.js';

/** @internal What native/desk.hpp binds in every module that has a desk. */
export interface DeskModule extends Runtime {
  readString(at: number): string;
  readView(at: number): string;
  writeString(at: number, value: string): void;
  defaultsOf(index: number): number;
  givenAt(index: number): number;
  givenList(index: number): number;
  clear(index: number, at: number): void;
  resize(index: number, at: number, count: number): number;
  layoutTable(): number;
  layoutSize(): number;
}

/** @internal A module, which everything of its kind on the page shares, and the structs that hold the options of a call. */
export class Desk<Module extends DeskModule> implements Source {
  readonly memory: Memory;
  readonly layout: Layout;
  readonly lists: NonNullable<Source['lists']>;
  readonly module: Module;
  /** For a table where C++ has numbers and the page has names. Set it before each call, because everything of a module shares the desk. */
  names?: NonNullable<Source['names']>;
  readonly #views = new Map<string, object>();
  constructor(module: Module, structs: Parameters<typeof readLayout>[1], enums: Enums) {
    this.memory = this.module = module;
    this.lists = module;
    const at = module.layoutTable() >> 2;
    this.layout = readLayout(module.HEAPU32.slice(at, at + module.layoutSize()), structs, enums);
  }
  readString(at: number): string { return this.module.readString(at); }
  readView(at: number): string { return this.module.readView(at); }
  writeString(at: number, value: string): void { this.module.writeString(at, value); }
  defaultsOf(index: number): number { return this.module.defaultsOf(index); }

  /** Write the options of the next call. What is left out has the default of C++. */
  give(struct: string, input: unknown, path: string): void {
    const key = `${struct} ${path}`;
    let view = this.#views.get(key);
    if (!view) {
      const at = this.module.givenAt(this.layout.get(struct)!.index);
      this.#views.set(key, (view = viewOf(this, struct, () => at, path)));
    }
    replace(view, input ?? {});
  }
  giveList(of: string, items: unknown, path: string): void { fill(this, of, this.module.givenList(this.layout.get(of)!.index), items, path); }
}
