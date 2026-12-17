# VSS PQC Bridge (Standalone Quantum-Resistant Crypto Service)

Allows any external application (Python, Go, Node.js, Rust, Java, .NET) to connect to VSS Post-Quantum Cryptography (ML-KEM-768, Stateless Hash-Based Signatures, SHA3-256, PQ AEAD) in two ways:

1. **In-Process Native Shared Library (`vss_pqc.dll` / `libvss_pqc.so`):**
   - Build: `gcc -shared -O2 -DVSS_PQC_SHARED -Ivss/include vss/src/pqc.c -o vss_pqc.dll`
   - Call `vss_mlkem768_*`, `vss_pqsig_*`, `vss_pqaead_*`, `vss_sha3_256` directly via `ctypes` / `cgo` / FFI.

2. **Localhost HTTP/JSON Sidecar (`pqc_service.vss`):**
   - Run: `vss run examples/flagship/vss_pqc_bridge/pqc_service.vss`
   - Endpoints: `GET /health`, `POST /kem/keygen`, `POST /kem/encaps`, `POST /kem/decaps`, `POST /sign/keygen`, `POST /sign`, `POST /verify`.
