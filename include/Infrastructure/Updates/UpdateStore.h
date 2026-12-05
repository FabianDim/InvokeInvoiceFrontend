#pragma once
#include "Infrastructure/Updates/UpdateSecurity.h"
#include <QStringList>
namespace Infrastructure::Updates {
bool safe_update_directory(const QString& directory);
QString update_root();
QString active_directory(const QString& root);
void set_active_directory(const QString& root, const QString& directory);
Manifest verify_staged(const QString& directory, const QString& current, bool fresh = false);
bool launch_verified_executable(const QString& path, const Manifest& manifest, qint64 wait_for_pid,
    const QStringList& extra_arguments = {}, qint64* child_pid = nullptr);
bool launch_verified(const QString& directory, const Manifest& manifest, qint64 wait_for_pid,
    const QStringList& extra_arguments = {}, qint64* child_pid = nullptr);
bool launch_cached_update();
bool wait_for_launcher(qint64 pid);
}
