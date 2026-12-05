// Windows integration fixture only. Never packaged with the application.
#include "Infrastructure/Updates/UpdateInstall.h"
#include "Infrastructure/Updates/UpdateStore.h"
#include <QCoreApplication>
#include <QFile>
#include <cstdio>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationVersion("0.9.1");
    const auto args = app.arguments();
    const auto value = [&](const QString& name) { const auto i = args.indexOf(name); return i > 0 && i + 1 < args.size() ? args[i + 1] : QString{}; };
    const auto root = qEnvironmentVariable("INVOICE_UPDATE_PROBE_ROOT");
    if (args.contains("--test-parent")) {
        std::puts("ready"); std::fflush(stdout);
        char line[32]; return std::fgets(line, sizeof(line), stdin) ? 0 : 1;
    }
    if (args.contains("--test-install")) {
        return Infrastructure::Updates::run_install_helper(value("--target"), "0.9.0", value("--sha").toLatin1(), value("--parent").toLongLong(),
            Infrastructure::Updates::read_bounded(root + "/test-public.pem", 4096), root,
            [](const QString& error) { std::fprintf(stderr, "%s\n", error.toUtf8().constData()); });
    }
    if (args.contains("--update-self-check")) {
        std::puts("InvokeInvoiceSystem 0.9.1"); return 0;
    }
    if (!Infrastructure::Updates::wait_for_launcher(value("--update-wait-pid").toLongLong())) return 2;
    Infrastructure::Updates::cleanup_update_stage(value("--update-cleanup"), root);
    QFile report(root + "/started.txt");
    if (!report.open(QIODevice::WriteOnly)) return 3;
    report.write(QCoreApplication::applicationFilePath().toUtf8());
    return 0;
}
