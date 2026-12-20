#ifndef VSS_RECOVERY_H
#define VSS_RECOVERY_H

#include "ast.h"
#include <stdbool.h>

/* Runs a newly submitted durable job file; returns process exit code (0 = ok, 1 = error). */
int vss_recovery_run_new(const char *source_path, const char *source_text, VSS_Block ast, bool json_mode);

/* CLI: vss history [--json] */
int vss_recovery_history(bool json_mode);

/* CLI: vss inspect <run-id> [--json] */
int vss_recovery_inspect(const char *run_id, bool json_mode);

/* CLI: vss verify <run-id> [--json] (read-only verification of state + artifacts) */
int vss_recovery_verify(const char *run_id, bool json_mode);

/* CLI: vss recovery-plan <run-id> [--json] (read-only recovery plan) */
int vss_recovery_plan(const char *run_id, bool json_mode);

/* CLI: vss resume <run-id> [--json] */
int vss_recovery_resume(const char *run_id, bool json_mode);

#endif
