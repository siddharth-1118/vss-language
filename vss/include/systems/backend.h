#ifndef VSS_SYSTEMS_BACKEND_H
#define VSS_SYSTEMS_BACKEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "systems/mir.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VSS_ARCH_UNKNOWN = 0,
    VSS_ARCH_X86_64,
    VSS_ARCH_AARCH64
} VSS_TargetArch;

typedef enum {
    VSS_OS_UNKNOWN = 0,
    VSS_OS_WINDOWS,
    VSS_OS_LINUX,
    VSS_OS_MACOS
} VSS_TargetOS;

typedef struct {
    VSS_TargetArch arch;
    VSS_TargetOS os;
    char triple[64];
    uint8_t pointer_size;
    bool is_pic;
} VSS_TargetConfig;

typedef struct {
    const char *name;
    const VSS_SysType *const *param_types;
    size_t param_count;
    const VSS_SysType *return_type;
    bool is_external;
} VSS_BackendFuncSig;

typedef struct VSS_CodegenBackend {
    const char *name;
    bool (*init)(const VSS_TargetConfig *target,
                 const char *module_name,
                 void **out_ctx,
                 VSS_TypeDiagList *diags);
    bool (*declare_global)(void *ctx,
                           const char *name,
                           size_t size,
                           size_t align,
                           bool is_mut,
                           VSS_TypeDiagList *diags);
    bool (*declare_function)(void *ctx,
                             const VSS_BackendFuncSig *sig,
                             VSS_TypeDiagList *diags);
    bool (*compile_function)(void *ctx,
                             const VSS_MirFunction *fn,
                             VSS_TypeDiagList *diags);
    bool (*emit_object)(void *ctx,
                        const char *output_path,
                        VSS_TypeDiagList *diags);
    void (*destroy)(void *ctx);
} VSS_CodegenBackend;

typedef struct {
    const char *backend_name; /* e.g., "cranelift" */
    const char *output_path;  /* .obj / .o output path */
    VSS_TargetConfig target;
    bool verbose;
    bool overwrite;
} VSS_BackendCompileOptions;

bool vss_backend_init(void);
void vss_backend_shutdown(void);

void vss_backend_detect_host_target(VSS_TargetConfig *out_cfg);
bool vss_backend_parse_target(const char *target_str,
                              VSS_TargetConfig *out_cfg,
                              VSS_TypeDiagList *diags);

const VSS_CodegenBackend *vss_backend_get(const char *name);
const char *vss_backend_cranelift_version(void);

bool vss_backend_compile_program(const VSS_MirProgram *prog,
                                 VSS_SysTypeChecker *tc,
                                 const VSS_BackendCompileOptions *opts);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_BACKEND_H */
