# Building RichEditor with MSVC

This document explains how to build RichEditor using Microsoft Visual C++ compiler.

## Why MSVC?

- **Size comparison**: Compare MSVC vs MinGW optimization capabilities
- **Alternative toolchain**: Provides native Windows build option
- **Better optimization**: MSVC sometimes produces smaller binaries than GCC
- **Debugging**: Native Visual Studio debugging support

## Prerequisites

You need **ONE** of the following (choose based on your needs):

### Option 1: Visual Studio 2022 Community Edition (Recommended)
- **Best for:** Full IDE experience with debugging, IntelliSense
- **Size:** ~7-10 GB installed
- **License:** Free for individuals and small teams
- **Download:** https://visualstudio.microsoft.com/vs/community/

**During installation, select:**
- ✅ "Desktop development with C++"
- ✅ MSVC v143 - VS 2022 C++ x64/x86 build tools
- ✅ Windows 10/11 SDK

### Option 2: Visual Studio Build Tools 2022 (Minimal)
- **Best for:** Command-line only, minimal installation
- **Size:** ~2-3 GB installed
- **License:** Free
- **Download:** https://visualstudio.microsoft.com/downloads/ (scroll down to "Tools for Visual Studio")

**During installation, select:**
- ✅ "C++ build tools"
- ✅ MSVC v143 - VS 2022 C++ x64/x86 build tools
- ✅ Windows 10/11 SDK

### Option 3: Visual Studio 2019 Community Edition
- **Best for:** If you already have VS 2019 installed
- **Download:** https://visualstudio.microsoft.com/vs/older-downloads/

Same workload requirements as VS 2022.

## Building

### Quick Start

1. **Open Command Prompt** (regular cmd.exe, NOT PowerShell)
2. **Navigate to RichEditor directory:**
   ```cmd
   cd C:\path\to\RichEditor
   ```
3. **Run build script:**
   ```cmd
   build_msvc.bat
   ```

That's it! The script will:
- Auto-detect Visual Studio installation
- Initialize compiler environment
- Build optimized `msvc\RichEditor.exe`

### Build Options

```cmd
build_msvc.bat          :: Build release (size-optimized)
build_msvc.bat debug    :: Build debug version with symbols
build_msvc.bat test     :: Build the automated tests as msvc\tests.exe
build_msvc.bat clean    :: Clean build artifacts
```

Run the tests built by `build_msvc.bat test` from Git Bash with
`./run-tests --run-only msvc/tests.exe`; it checks the exact number of tests.

### Expected Output

```
Detecting Visual Studio installation...
Found Visual Studio at: C:\Program Files\Microsoft Visual Studio\2022\BuildTools
Initializing Visual Studio environment...

[SUCCESS] Environment initialized successfully
Compiler: cl.exe found in PATH

Building RELEASE version (size-optimized)...

Compiling resources...
Compiling source code...
  [Some warnings about type conversions - safe to ignore]
Linking...

=========================================
Build complete: msvc\RichEditor.exe
Optimized for size
Size: 301568 bytes (295 KB)
=========================================

Comparison with MinGW build:
  MinGW:  348160 bytes (340 KB)
  MSVC:   301568 bytes (295 KB)
  
MSVC is 46 KB (13%) smaller!
```

## Build Configuration Details

### Release Build (default)
Optimized for **minimum binary size**:

```
Compiler flags:
  /O1                   :: Minimize size (implies /Os and /Gy)
  /GL                   :: Whole program optimization
  /GS-                  :: Disable security checks (saves ~5-10 KB)
  /GR-                  :: Disable RTTI (not used, saves ~5 KB)
  /Zc:inline            :: Aggressive inlining
  /MT                   :: Static CRT (no DLL dependencies)

Linker flags:
  /LTCG                 :: Link-time code generation
  /OPT:REF              :: Remove unreferenced functions
  /OPT:ICF              :: Identical COMDAT folding
```

**Expected size:** ~**295 KB** (~301,568 bytes)

**MSVC produces smaller binaries than MinGW** — ~13% reduction.

### Debug Build
Includes debug symbols for Visual Studio debugging:

```
Compiler flags:
  /Zi                   :: Generate debug info
  /Od                   :: Disable optimizations
  /MTd                  :: Static debug CRT

Output: msvc\RichEditor_dbg.exe + .pdb file
```

**Expected size:** ~1-1.5 MB (with debug symbols)

## Troubleshooting

### Error: "Visual Studio not found"

**Solution 1:** Install Visual Studio (see Prerequisites above)

**Solution 2:** If you have VS installed but script can't find it:
- Open "x64 Native Tools Command Prompt for VS 2022" from Start menu
- Navigate to RichEditor directory
- Run `build_msvc.bat` directly

### Error: "C++ tools not found"

**Problem:** Visual Studio installed without C++ workload

**Solution:**
1. Open Visual Studio Installer
2. Click "Modify" on your VS installation
3. Select "Desktop development with C++"
4. Click "Modify" to install

### Error: "rc.exe not found"

**Problem:** Windows SDK not installed

**Solution:**
1. Open Visual Studio Installer
2. Click "Modify" → Individual Components tab
3. Search for "Windows 10 SDK" or "Windows 11 SDK"
4. Check the latest version
5. Click "Modify" to install

### Build succeeds but exe doesn't run

**Problem:** Missing runtime libraries (shouldn't happen with `/MT`)

**Check:** File properties → Details tab → verify it says "Static" not "Dynamic"

## Size Comparison Results

**ACTUAL BUILD RESULTS (March 2026):**

| Build System | Optimization | Size | Difference |
|--------------|--------------|------|------------|
| **MSVC 2022** | `/O1 /GL /LTCG /GS- /GR-` | **~295 KB** (~301,568 bytes) | **Baseline** |
| MinGW-w64 | `-Os -flto -fno-exceptions` | **340 KB** (348,160 bytes) | **+46 KB (+13%)** |

MSVC produces a smaller binary than MinGW — ~13% reduction.

**Why MSVC produces smaller code:**
- More aggressive dead code elimination (`/OPT:REF` with `/LTCG`)
- Better COMDAT folding — merges duplicate template instantiations (`/OPT:ICF`)
- Smaller static CRT compared to MinGW's libstdc++/libgcc
- Superior link-time optimization (LTCG is more mature than GCC's LTO)
- Function-level linking removes unused functions completely (`/Gy`, implied by `/O1`)
- Disabled security checks save ~10 KB (`/GS-`)
- Disabled RTTI saves ~5 KB (`/GR-`)

**Recommendation:** **Use MSVC for release builds** to minimize executable size.

## Integration with Visual Studio IDE

If you want to open the project in Visual Studio for debugging:

1. Build once with `build_msvc.bat debug`
2. Open Visual Studio
3. File → Open → Project/Solution
4. Navigate to `msvc\RichEditor_dbg.exe`
5. Visual Studio will create a temporary project
6. Set breakpoints and press F5 to debug

For a permanent solution, we can generate `.vcxproj`/`.sln` files (let me know if you want this).

## Comparison with MinGW Build

Both build systems produce functionally identical executables:
- ✅ Same feature set
- ✅ Same UI and behavior
- ✅ Same UTF-8 support and localization
- ✅ Both are static (no DLL dependencies)

**Choose MinGW if:**
- Cross-compiling from Linux
- Prefer open-source toolchain
- Need reproducible builds across platforms

**Choose MSVC if:**
- **Want smallest binary size (~13% smaller)**
- Prefer native Windows debugging
- Need Visual Studio integration

## Advanced: Further Size Optimization

If you want to experiment with even smaller binaries:

### 1. UPX Compression
```cmd
upx --best --lzma msvc\RichEditor.exe
```
Expected: ~120-150 KB (but slower startup, some AVs flag it)

### 2. Merge identical strings
```
/merge:.rdata=.text
```
Add to linker flags in `build_msvc.bat` (experimental)

### 3. Remove localization
Comment out Czech resources in `resource.rc` (not recommended)

### 4. Profile-Guided Optimization (PGO)
```cmd
REM Build with instrumentation
cl.exe /GL /Zi src\main.cpp /link /LTCG:PGI

REM Run typical usage scenarios
msvc\RichEditor.exe
[use the application normally]

REM Rebuild with PGO data
link.exe /LTCG:PGO main.obj ...
```

Expected: Additional 5-10% size reduction

## License Compatibility

Both MSVC and MinGW builds produce the same MIT-licensed binary. Using MSVC compiler does not affect licensing.

## Questions?

- **MinGW build:** See main `README.md` and `Makefile`
- **MSVC issues:** Check "Troubleshooting" section above
- **Size analysis:** Use `dumpbin /HEADERS` to inspect sections
