# Freestanding compiler import

Pinned source and original SHA-256 hashes: `UPSTREAM.json`. License: `LICENSE`.
Only the lexer, parser, optimizer, symbol tables, ARM64 emitter and FFI bridge
are imported. No SDL, hosted filesystem, audio, threads, HCRT or task scheduler.

`PORT.patch` records every modification to imported source. `make check-upstream`
reverses it in a temporary directory and checks every original file's hash.
Normal builds use vendored files and need neither a sibling checkout nor network.

Port changes:

- Generate direct comparisons for sparse switch cases instead of allocating a
  jump-table slot for every value between the lowest and highest case. Dense
  switches retain the existing table dispatch. Case ranges and table filling
  handle the signed 64-bit endpoints without overflow; an implicit case after
  the maximum value is rejected.
- Let the ARM64 host attach the real DolDoc reader to nested include frames
  after document startup. Owned readers close at normal EOF and compiler
  cleanup; their managed allocations participate in statement rollback.
- Reject a missing assignment operand type with a compiler diagnostic,
  including malformed document input that has no expression at that position.
- Accept `no_warn` lists of existing locals and arguments without generating
  reads or other runtime code; reject missing names and malformed lists.
- Expand `__DIR__`, `__FILE__` and `__LINE__` from the originating source
  frame, including nested includes and macro expansions. Guest paths remain
  absolute so an application's `Cd(__DIR__)` works from any current directory.
- Keep the address of any remaining inline array row during subscript
  lowering, including its pointer-width result. Loading an intermediate
  two-dimensional row as a pointer read its first element instead, breaking
  `CGrGlobals` brush bounds and other inline member arrays.
- Lower ZealOS's address-of form for integer bit-index constants as the
  immediate index. This supports stock calls such as `Bt(&flags, &SPf_SEL)`;
  ordinary pointer address-of still uses the existing pointer lowering paths.

- Accept standalone `"";` as an empty Print while retaining the dynamic-format
  prefix form `"" format, args;`. Popup-generated source can contain an empty
  display-control statement under the bounded text formatter.

- Notify the host after a function definition compiles successfully, allowing
  the guest task's pinned-layout `last_fun` view to track the native function.
  The native compiler's function metadata remains a separate layout.
- Link the lexer to the active guest compiler option word. Enforce
  `OPTf_DECIMAL_ONLY` and `OPTf_NO_FLOATS` for numeric constants, and keep
  function locals/parameters on the stack under `OPTf_NO_REG_VAR`. Refresh
  guest include metadata before executing preprocessor expressions.
- Keep newlines stored in macro expansions from ending a surrounding
  `#assert` / `#if` directive before the real source newline.
- End lexer diagnostics with a newline so the host recovery message starts
  on its own terminal line.
- Select Aiwnios' non-Darwin ARM register convention on freestanding ELF.
- Initialize keywords per symbol table so a discarded session can restart.
- Resolve absolute includes without adding the current source directory.
  Qualified paths (including bootstrap `disk:` paths) also bypass that
  prefix; a root-level qualified include retains its qualifier for children.
- Avoid `log10` when reading decimal literals; use integer digit counting.
- Bound diagnostic and include-path formatting; handle diagnostics at EOF.
- Preserve relational chains through constant folding (the backend implements
  HolyC chained comparisons; folding an inner compare changed their meaning).
- Accept UTF-8 identifier bytes used in upstream source and consume file-scope
  `public` declarations in the single global symbol table.
- Evaluate `#assert` and fail a module when its layout expression is false.
  Mid-switch or mid-function `#assert` (DocPlain / DocRecalcLib) only drains
  the line: nesting CmpCtrl on the shared lexer there turns the next keyword
  into an ordinary name.
- Bounds-check unbounded `switch [expr]` jump tables (out-of-range → default).
  DocPlain's `switch [type]` has holes below the first case (e.g. `DOCT_TEXT`).
  Materialize bounded and unbounded switch selectors before dispatch; otherwise
  an unbounded switch on a byte-sized struct member (DocHighlight's `s->state`)
  compared the address-mode operand instead of the state value.
- Allow `*array` on 1D members (DocRecalcLib `*doc->filename.name` drive letter).
- Support class-scoped `$$` layout offsets, including member placement and
  trailing class size; reject negative or oversized offsets.
- Restore preprocessor branch state for false `#if` conditions and accept
  ZealOS's quoted `#define "Help/Category"` metadata form.
- Parse ZealOS `_intern` and named `_extern`/`_import` declarations. Preserve
  symbolic and macro-expanded numeric intrinsic identifiers; preserve an
  existing host function binding only when the redeclared signature agrees;
  reject calls to unbound ARM64 intrinsics or named external symbols, and use
  of unbound external data.
- Reset ARM64 emitter instruction tracking for each top-level IR instruction;
  otherwise a stale pointer can overwrite a reused label and crash cleanup.
  Clear it around the prologue/root-emission boundaries as well: a constant
  expression's freed IR must not receive FP-register save bits in a later
  prologue.
- Reject guest try/catch until its runtime exists.
- Native AArch64 FS/GS segment-register loads are not implemented. Stock
  `Fs->field` and `Gs->field` source spellings can resolve through the bound
  zero-argument intrinsics where both declarations are available, but the
  startup `__DIR__` path still has an unresolved null task-context load; see
  the direct StartOS acceptance record.
- Emit declaration-time stores for complete one-dimensional local scalar array
  brace initializers, so values can come from the current call frame.
- Accept ZealOS file-scope array lists that omit the opening brace while still
  requiring the upstream closing brace; nested aggregate initializers retain
  the normal brace rules.
- Do not use `ic_class-1` / `ic_class[-1]` on function-pointer types: those are
  single `CHashFun` objects, not the `CHashClass` star array. Indexing
  `U0 (**fp)(I64)` (as in KeyDev's ctrl-alt table) keeps `RT_FUNC` and uses
  the funptr's own pointer width.
- Collapse `$$` to `$` in string/char literals (ZealOS dollar escape).
- Clear the lexer lookahead character at EOF. An unterminated directive must
  report an error instead of repeatedly reusing the last character. Macro
  expansion at EOF also tolerates an exhausted file stack and initializes its
  file-kind field.
- Type multi-star funptrs (`(**fp)(...)`) as `RT_PTR` so member loads are
  kept; only single-star funptrs stay `RT_FUNC`. Otherwise `fp[i]` writes at
  the member's address and smashes adjacent globals.
- When expanding `.`/`->` of an `RT_FUNC` member, emit the load `IC_DEREF` as
  `RT_PTR`. Leaving it `RT_FUNC` made the ARM backend skip the load, so
  `doc->user_put_s` was always the member address and `DocPrintPartial`
  called it.
- Accept ZealOS `sizeof(expr)` (not only `sizeof(Type)`), including member
  array sizes such as `sizeof(doldoc.default_de_flags)` in DocInit.
- Reject missing expression operands and unmatched grouping/index delimiters
  before emitting their operators. Malformed `return (1+);` previously reached
  pointer expansion with a missing operand and faulted instead of reporting a
  catchable compiler error. Empty and omitted function arguments remain valid.

The freestanding C support and host API are in `src/zc/`. See
`COMPATIBILITY.md` for the tested scope and deliberate runtime limitations.

The Budget integration also retains string/integer member metadata for form
reflection, infers `lastclass` from the actual preceding argument type, and
keeps inferred name buffers alive when emitted code owns its string data.
Implicit no-argument calls after an address argument use the current operator
stack; a preceding argument's RPN must not turn them into function addresses.
The original ZealOS compiler's class/member layout is accessed through a
separate form-reflection adapter, rather than by casting Aiwnios metadata.
Guest forward aliases also follow a later ABI-compatible definition in the
same task, including repeated application loads. Their calls and function
addresses use a slot; ordinary direct calls and native adapter bindings keep
their original behavior.
