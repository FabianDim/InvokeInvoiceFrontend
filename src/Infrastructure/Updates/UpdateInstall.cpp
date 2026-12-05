#include "Infrastructure/Updates/UpdateInstall.h"
#include "Infrastructure/Updates/UpdateStore.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QMessageBox>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <stdexcept>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace Infrastructure::Updates {
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void atomic_copy(const QString& from, const QString& to) {
    QFile source(from);
    QSaveFile destination(to); destination.setDirectWriteFallback(false);
    require(source.open(QIODevice::ReadOnly) && destination.open(QIODevice::WriteOnly),
        "Could not prepare the replacement. Check the app folder's write permissions.");
    while (!source.atEnd()) {
        const auto bytes = source.read(1024 * 1024);
        require(!bytes.isEmpty() && destination.write(bytes) == bytes.size(), "Could not copy the update safely.");
    }
    require(destination.commit(), "Could not replace the app. Close other copies and try again.");
}
void write_result(const QString& path, const QByteArray& value) {
    QSaveFile file(path); file.setDirectWriteFallback(false);
    require(file.open(QIODevice::WriteOnly) && file.write(value) == value.size() && file.commit(),
        "Could not communicate with the running app.");
}
QProcessEnvironment update_environment() {
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("QT_PLUGIN_PATH"); env.remove("QT_QPA_PLATFORM_PLUGIN_PATH");
    env.insert("QT_QPA_PLATFORM", "windows"); env.insert("QT_ASSUME_STDERR_HAS_CONSOLE", "1");
    return env;
}
bool same_path(const QString& left, const QString& right) {
    return QFileInfo(left).canonicalFilePath().compare(QFileInfo(right).canonicalFilePath(), Qt::CaseInsensitive) == 0;
}
bool owned_stage(const QString& stage, const QString& root = update_root()) {
    const QFileInfo info(stage);
    return safe_update_directory(stage) && safe_update_directory(root) &&
        QDir(info.absolutePath()) == QDir(root) &&
        QRegularExpression("^release-[A-Za-z0-9]{6}$").match(info.fileName()).hasMatch();
}
}

QByteArray executable_digest(const QString& path) {
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.suffix().compare("exe", Qt::CaseInsensitive) != 0 ||
        !safe_update_directory(info.absolutePath()) || info.size() <= 0 || info.size() > maximum_download) return {};
#ifdef Q_OS_WIN
    const auto attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
#endif
    QFile file(path); if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) ? hash.result().toHex() : QByteArray{};
}

void replace_executable(const QString& stage, const QString& target, const QByteArray& previous_digest,
    const Manifest& manifest, const std::function<bool()>& start_replacement, const QString& cache_root) {
    require(safe_update_directory(stage) && !same_path(stage + "/application.exe", target), "Invalid update location.");
    require(previous_digest.size() == 64 && executable_digest(target) == previous_digest, "The current app changed. No update was installed.");
    require(verify_file(stage + "/application.exe", manifest), "The update checksum does not match.");
    QLockFile lock(target + ".invoke-update.lock");
    require(lock.tryLock(0), "Another update is already running.");
    QTemporaryDir backup(QFileInfo(target).absolutePath() + "/.invoke-update-XXXXXX");
    require(backup.isValid(), "The app folder is not writable. Move the app to a folder you own, then try again.");
    const auto previous = backup.filePath("previous.exe");
    const auto replacement = backup.filePath("replacement.exe");
    require(QFile::copy(target, previous) && executable_digest(previous) == previous_digest,
        "Could not preserve the current app for rollback.");
    require(QFile::copy(stage + "/application.exe", replacement) && verify_file(replacement, manifest),
        "Could not prepare a verified replacement.");
    // Older installations use an active cache folder as their stable app path.
    // Keep its signed metadata consistent so their original shortcut still works.
    const auto target_directory = QFileInfo(target).absolutePath();
    const bool cached = !cache_root.isEmpty() && QFileInfo(target).fileName() == "application.exe" &&
        QDir(target_directory) == QDir(active_directory(cache_root));
    if (cached) for (const auto* name : {"manifest.json", "manifest.sig"})
        require(QFile::copy(target_directory + '/' + name, backup.filePath(name)), "Could not preserve cached update metadata.");
    bool replaced = false;
    try {
        require(executable_digest(target) == previous_digest, "The current app changed while preparing its update.");
        atomic_copy(replacement, target); replaced = true;
        if (cached) for (const auto* name : {"manifest.json", "manifest.sig"}) atomic_copy(stage + '/' + name, target_directory + '/' + name);
        require(verify_file(target, manifest) && start_replacement(), "The updated app did not start correctly.");
    } catch (...) {
        if (replaced) {
            try {
                atomic_copy(previous, target);
                if (cached) for (const auto* name : {"manifest.json", "manifest.sig"}) atomic_copy(backup.filePath(name), target_directory + '/' + name);
                require(executable_digest(target) == previous_digest, "Rollback verification failed.");
            } catch (...) {
                backup.setAutoRemove(false);
                throw std::runtime_error(QString("Update failed. The previous app is preserved at %1.").arg(previous).toStdString());
            }
        }
        throw;
    }
}

bool start_install_helper(const QString& stage, const Manifest& manifest, qint64* helper_pid) {
    const auto target = QCoreApplication::applicationFilePath();
    const auto digest = executable_digest(target);
    if (!owned_stage(stage) || digest.isEmpty()) return false;
    return launch_verified(stage, manifest, QCoreApplication::applicationPid(), {
        "--apply-update-target", target, "--apply-update-version", QCoreApplication::applicationVersion(),
        "--apply-update-sha", QString::fromLatin1(digest)}, helper_pid);
}

int run_install_helper(const QString& target, const QString& previous_version, const QByteArray& previous_digest, qint64 parent_pid,
    const QByteArray& public_key, const QString& supplied_root, const std::function<void(const QString&)>& report_error) {
#ifdef Q_OS_WIN
    const auto root = supplied_root.isEmpty() ? update_root() : supplied_root;
    const auto stage = QCoreApplication::applicationDirPath();
    HANDLE parent = nullptr;
    bool parent_exited = false;
    try {
        require(owned_stage(stage, root), "The update helper is not in a valid staging folder.");
        const auto manifest = verify_manifest(read_bounded(stage + "/manifest.json", 16384),
            read_bounded(stage + "/manifest.sig", 64), public_key, previous_version);
        require(verify_file(stage + "/application.exe", manifest), "The update helper checksum is incorrect.");
        require(manifest.version == QCoreApplication::applicationVersion(), "The update helper version is incorrect.");
        require(parent_pid > 0 && parent_pid <= MAXDWORD && parent_pid != GetCurrentProcessId(), "Invalid update parent.");
        parent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(parent_pid));
        require(parent != nullptr, "The running app could not be verified. Try the update again.");
        wchar_t image[32768]; DWORD length = 32768;
        require(QueryFullProcessImageNameW(parent, 0, image, &length) && same_path(target, QString::fromWCharArray(image, length)),
            "The update destination is not the running app.");
        require(previous_digest.size() == 64 && executable_digest(target) == previous_digest, "The current app changed. Try the update again.");
        // Establish the process handle before acknowledging readiness. The parent
        // only closes after this, avoiding PID reuse and launch/exit races.
        write_result(stage + "/install.ready", QByteArray::number(QCoreApplication::applicationPid()));
        const auto waited = WaitForSingleObject(parent, 30000);
        CloseHandle(parent); parent = nullptr;
        require(waited == WAIT_OBJECT_0, "The app did not close. No update was installed."); parent_exited = true;
        replace_executable(stage, target, previous_digest, manifest, [&]() {
            QProcess check; check.setProgram(target); check.setArguments({"--update-self-check", "--no-update-handoff"});
            check.setWorkingDirectory(QFileInfo(target).absolutePath()); check.setProcessEnvironment(update_environment());
            check.start();
            if (!check.waitForFinished(20000)) { check.kill(); check.waitForFinished(5000); return false; }
            if (check.exitStatus() != QProcess::NormalExit || check.exitCode() != 0 ||
                QString::fromUtf8(check.readAllStandardOutput()).trimmed() != "InvokeInvoiceSystem " + manifest.version) return false;
            return launch_verified_executable(target, manifest, QCoreApplication::applicationPid(),
                {"--no-update-handoff", "--update-cleanup", stage});
        }, root);
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        if (parent) CloseHandle(parent);
        if (owned_stage(stage, root)) {
            try { write_result(stage + "/install.error", QByteArray(error.what())); } catch (...) {}
        }
        if (parent_exited) {
            if (report_error) report_error(QString::fromUtf8(error.what()));
            else QMessageBox::warning(nullptr, "Update could not finish", QString::fromUtf8(error.what()));
            if (executable_digest(target) == previous_digest) {
                QProcess process; process.setProgram(target); process.setWorkingDirectory(QFileInfo(target).absolutePath());
                process.setProcessEnvironment(update_environment());
                process.setArguments({"--no-update-handoff", "--update-wait-pid", QString::number(QCoreApplication::applicationPid()), "--update-cleanup", stage});
                process.startDetached();
            }
        }
        return EXIT_FAILURE;
    }
#else
    Q_UNUSED(target); Q_UNUSED(previous_version); Q_UNUSED(previous_digest); Q_UNUSED(parent_pid);
    Q_UNUSED(public_key); Q_UNUSED(supplied_root); Q_UNUSED(report_error);
    return EXIT_FAILURE;
#endif
}

void cleanup_update_stage(const QString& stage, const QString& supplied_root) {
    const auto root = supplied_root.isEmpty() ? update_root() : supplied_root;
    if (!owned_stage(stage, root) || same_path(stage, QCoreApplication::applicationDirPath()) ||
        QDir(stage) == QDir(active_directory(root))) return;
    // Only our known staging files; never recursively remove an arbitrary path.
    const QStringList names{"application.exe", "manifest.json", "manifest.sig", "install.ready", "install.error"};
    const auto entries = QDir(stage).entryList(QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) if (!names.contains(entry) || QFileInfo(stage + '/' + entry).isSymLink()) return;
    if (QFile::exists(stage + "/application.exe") && !QFile::remove(stage + "/application.exe")) return;
    for (const auto& name : names.mid(1)) QFile::remove(stage + '/' + name);
    QDir().rmdir(stage);
}
}
