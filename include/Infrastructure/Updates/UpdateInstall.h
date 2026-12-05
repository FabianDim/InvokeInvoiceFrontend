#pragma once
#include "Infrastructure/Updates/UpdateSecurity.h"
#include <functional>

namespace Infrastructure::Updates {
QByteArray executable_digest(const QString& path);
// The caller supplies an already verified manifest. The replacement is checked
// again after copying; a failed health check restores the previous executable.
void replace_executable(const QString& stage, const QString& target, const QByteArray& previous_digest,
    const Manifest& manifest, const std::function<bool()>& start_replacement,
    const QString& cache_root = {});
bool start_install_helper(const QString& stage, const Manifest& manifest, qint64* helper_pid);
int run_install_helper(const QString& target, const QString& previous_version,
    const QByteArray& previous_digest, qint64 parent_pid, const QByteArray& public_key = trusted_public_key(),
    const QString& root = {}, const std::function<void(const QString&)>& report_error = {});
void cleanup_update_stage(const QString& stage, const QString& root = {});
}
