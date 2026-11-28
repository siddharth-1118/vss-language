# VSS Native Interoperability & Optional Python Bridge Plan
**Project:** Very Simple Syntax (VSS) Programming Language  
**Target Architecture:** VSS Native C FFI & Python Interoperability  
**Author / Maintainer:** Vooka Sai Siddharth  
**Document Version:** 1.0.0 (Milestone 1 Interoperability Plan)  
**Date:** 2026-11-08  

---

## 1. Architectural Strategy

Rather than reinventing every legacy library from scratch, modern programming languages achieve rapid ecosystem expansion by cleanly interfacing with the global standard: **C ABI (Application Binary Interface)**.

### Two-Tier Interoperability Strategy:
1. **Tier 1: Native C Foreign Function Interface (`vss-ffi`):**  
   First-class, zero-overhead dynamic library loading and native C function invocation on Windows (`.dll`), Linux (`.so`), and macOS (`.dylib`).
2. **Tier 2: Optional Python Migration Bridge (`vss-python-bridge`):**  
   An optional bi-directional bridge enabling VSS programs to call existing Python modules (NumPy, PyTorch, Pandas, Scikit-learn) during migration phases without making Python a permanent or mandatory dependency.

---

## 2. Tier 1: Native C FFI Architecture (`vss-ffi`)

### 1. Dynamic Library Loader
The runtime utilizes platform-native dynamic loaders:
- **Windows:** `LoadLibraryA()`, `GetProcAddress()`, `FreeLibrary()`
- **POSIX (Linux / macOS):** `dlopen()`, `dlsym()`, `dlclose()`

### 2. Native Type System
To translate between VSS values and C memory representations, `vss-ffi` defines standard ABI primitives:

| VSS FFI Type | Equivalent C Type | Size (Bytes) | Marshaling Logic |
| :--- | :--- | :---: | :--- |
| `ffi.INT8` | `int8_t` | 1 | Unbox `VSS_VAL_NUMBER` to signed 8-bit integer |
| `ffi.INT32` | `int32_t` | 4 | Unbox `VSS_VAL_NUMBER` to signed 32-bit integer |
| `ffi.INT64` | `int64_t` | 8 | Unbox `VSS_VAL_NUMBER` to signed 64-bit integer |
| `ffi.FLOAT` | `float` | 4 | Unbox `VSS_VAL_NUMBER` to 32-bit single precision |
| `ffi.DOUBLE` | `double` | 8 | Unbox `VSS_VAL_NUMBER` to 64-bit double precision |
| `ffi.STRING` | `const char*` | Pointer | Pointer to null-terminated `chars` in `VSS_ValString` |
| `ffi.POINTER`| `void*` | Pointer | Raw memory address wrapped in `VSS_VAL_POINTER` |
| `ffi.STRUCT` | `struct` | Dynamic | Packed memory block according to C layout alignment |

### 3. VSS Syntax Example
```vss
grab ffi

note Load standard C library
make libc becomes ffi.load("msvcrt.dll")

note Bind native puts function: int puts(const char *str)
make native_puts becomes libc.bind("puts", [ffi.STRING], ffi.INT32)

note Call native function directly
native_puts("Hello from native Windows C runtime via VSS!")
```

### 4. Native Structs & Callbacks
```vss
note Define C struct: struct Point { int x; int y; };
make Point becomes ffi.struct([
    map [ "name": "x", "type": ffi.INT32 ],
    map [ "name": "y", "type": ffi.INT32 ]
])

make pt becomes Point.allocate()
pt.set("x", 100)
pt.set("y", 200)

note Native callback passing VSS closure to C function pointer
make on_event becomes ffi.callback([ffi.INT32], ffi.VOID, { code ->
    say "Native callback received event code: " + code
})
```

---

## 3. Tier 2: Optional Python Bridge (`vss-python-bridge`)

### Critical Guardrail:
The Python bridge is strictly an **optional migration aid**. VSS will never rely on Python as an internal dependency or hidden backend.

### Architecture:
`vss-python-bridge` links dynamically to `python3xx.dll` / `libpython3.so` via the CPython C-API (`Py_Initialize()`, `PyImport_ImportModule()`, `PyObject_CallObject()`).

```
┌────────────────────────────────────────────────────────┐
│                   VSS APPLICATION                      │
└──────────────────────────┬─────────────────────────────┘
                           │
                 [ vss-python-bridge ]
                           │
             ┌─────────────┴─────────────┐
             ▼                           ▼
    [ Python C-API Engine ]     [ Zero-Copy Buffer ]
   (Py_Initialize / PyCall)     (Arrow / Buffer Protocol)
             │                           │
             ▼                           ▼
   [ Python 3.x Runtime ] ──▶ [ NumPy / PyTorch / Pandas ]
```

### 1. Calling Python Modules from VSS
```vss
grab python

note Initialize embedded Python runtime
make py becomes python.init()

note Import a Python library
make np becomes py.import("numpy")

note Call Python functions seamlessly
make py_arr becomes np.call("arange", [10])
say "Python array: " + py_arr.call("tolist", [])

note Passing data back and forth
make math becomes py.import("math")
make root becomes math.call("sqrt", [64])
say "Result: " + root
```

### 2. Zero-Copy Tensor & Array Exchange
When transferring large numeric arrays or tensors between VSS and Python:
- The bridge implements the **Python Buffer Protocol (`Py_buffer`)** and **Arrow C Data Interface**.
- VSS contiguous buffers (`VSS_ValBuffer`) are shared directly with NumPy `ndarray` memory without copying or serialization overhead.

### 3. Error Propagation & Safety
- Python exceptions (`PyErr_Occurred`) are intercepted at the C layer and translated into structured VSS runtime errors, preserving the Python stack trace in the error description.
- Python reference counts (`Py_INCREF`, `Py_DECREF`) are tied to VSS object lifecycle management (`vss_value_retain`, `vss_value_release`) to prevent memory leaks across language boundaries.
