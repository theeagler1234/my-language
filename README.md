# AXL

**A modular, data-flow programming language built around hardware pinouts, directory-scoped reactivity, and zero built-in math.**

AXL treats functions like physical microchips with numbered input pins (`/1\`, `/2\`) and output pins (`/out-1\`, `/out-2\`). Instead of relying on built-in arithmetic operators (`+`, `-`, `*`, `/`), AXL compiles fundamental boolean logic gates (`if` / `else`) into reusable binary `.ref` artifacts—allowing you to build everything from Half-Adders to full ALUs from the ground up.

---

## Key Features

* **Zero Built-In Arithmetic:** `+`, `-`, `*`, `/`, and `%` do not exist in the compiler. All math is constructed from pure boolean logic gates and packaged into `.ref` binary libraries.
* **Hardware Pinout Functions:** Functions (`fn add`) expose explicit input pins (`/1\`, `/2\`), numbered output pins (`/out-1\`, `/out-2\`), and optional circuit-breaker error pins (`/err\`).
* **Fault-Tolerant Module Compilation:** Modules compile independently. If one module fails due to a variable conflict or broken `pull`, the compiler pinpoints the exact `file:line` in the terminal while allowing unaffected modules to compile and run.
* **Airtight Directory Scoping:** Leaf `.axl` files in the same folder share a reactive variable namespace automatically, while directory boundaries remain strictly isolated unless routed through `module.axl` and `pull`.
* **Zero-Ambiguity Delimiters:** Every token type uses its own distinct delimiter so the lexer never relies on context.
* **Compiled `.ref` Hook Artifacts:** Publish read-only libraries (`-export`) or live two-way modding hooks (`-expose`) into opaque binary `.ref` files without exposing source code.

---

## Quick Start

### 1. Build the Compiler
Requires any C11-compatible compiler (`gcc` or `clang`):

```bash
gcc -Wall -Wextra -std=c11 axl_compiler.c -o axl
```
# 2. Run the Built-In Two-Project Demo
Running `--demo` generates a complete two-project workspace (`math_core` and `cli_calc`), compiles boolean logic gates into `math_core.ref`, and executes binary addition (3 + 2 = 5) across the `.ref` boundary:
``` bash 
./axl --demo
```
3. Compile Your Own Project
Point axl at any project's registry.bdy manifest:
```
./axl path/to/registry.bdy
```
# Project Architecture
```
project-root/
├── registry.bdy          # Project manifest, strict x.x.x version, & [src]/[ref] paths
├── shared_refs/          # Compiled binary .ref hook artifacts
└── src/
    ├── main.axl          # Root entry point, inbound `import ref`, & outbound `hooks:`
    └── gates/
        ├── module.axl    # Directory gatekeeper (`import`, `import sub`, `pull`)
        └── adders.axl    # Leaf file (shares variables with siblings in /gates/)
```
# The 4-Step Build Pipeline
Parse registry.bdy: Validates Pname, strict x.x.x semantic versioning, authorized dependencies, and [src]/[ref] mappings.

Ingest .ref Files: Loads authorized .ref binaries into the root symbol table.

Compile [src] Module-by-Module: Validates directory-scoped variables, enforces single-file initialization rules, and checks pull visibility chains.

Emit .ref Output: Serializes hooks: from main.axl into a binary .ref artifact for downstream projects.

# Syntax & Delimiter Reference
Delimiter,Role,Example
# ...,Comment,# 1-bit half adder
"""...""",Identifier,"""current_val"", ""half_adder"""
_..._,String literal,"_OK_, __ (empty string)"
"&""...""&",Reactive link,"""display"" = &""current_val""&"
[...],Target path,"[gates/module.axl], [math_core.ref]"
/N\,Input pin,"/1\, /2\"
/out-N\,Output pin,"/out-1\, /out-2\"
/err\,Error pin,"/err\ = ""error_msg"""
-flag,Hook modifier,"-export, -expose"

# Example: Pure Logic-Gate Addition
Defining a Half-Adder & Full-Adder (`gates/adders.axl`)
"ha_s1" = 0
"ha_c1" = 0
"ha_c2" = 0

# /1\ = Bit A, /2\ = Bit B -> /out-1\ = Sum, /out-2\ = Carry
fn add "half_adder" {
    if /1\ == 0 and /2\ == 0 {
        0 = /out-1\
        0 = /out-2\
    } else if /1\ == 1 and /2\ == 1 {
        0 = /out-1\
        1 = /out-2\
    } else {
        1 = /out-1\
        0 = /out-2\
    }
}

# Chaining Half-Adders into a Full-Adder via `fn pull`
```
fn add "full_adder" {
    fn pull "half_adder" {
        /1\ = /1\
        /2\ = /2\
        /out-1\ = "ha_s1"
        /out-2\ = "ha_c1"
    }
    fn pull "half_adder" {
        /1\ = "ha_s1"
        /2\ = /3\
        /out-1\ = /out-1\
        /out-2\ = "ha_c2"
    }
    if "ha_c1" == 1 or "ha_c2" == 1 {
        1 = /out-2\
    } else {
        0 = /out-2\
    }
}
```

# Exporting & Consuming via .ref
```
# math_core/src/main.axl
import "Gates" : [gates/module.axl]

hooks:
    function -export "Gates.half_adder"
    function -export "Gates.full_adder"
```
```
# cli_calc/src/main.axl
import ref "Math" : [math_core.ref]
import "ALU" : [alu/module.axl]
```
Roadmap (v0.1 CLI Runtime)
[x] Line-tagged lexer with distinct token delimiters

[x] registry.bdy manifest parser & strict semver enforcement

[x] Fault-tolerant module-by-module compilation & duplicate-init conflict detection

[x] Binary .ref serialization (function -export / variable -export)

[x] Logic-gate Tree-Walk Executor (if/else, halt, /err\ pin routing)

[ ] loop & break control flow blocks

[ ] Built-in CLI I/O pins (term_ask / term_say) for interactive terminal apps

[ ] Live runtime IPC bridge for -expose modding hooks
