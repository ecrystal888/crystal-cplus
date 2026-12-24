#include "crystal/ide/application_runtime.hpp"
#include "main_window.hpp"

#include <QApplication>
#include <QDir>
#include <QStandardPaths>

#include <filesystem>
#include <memory>

int main(int argc, char* argv[]) {
    QApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("Crystal"));
    QCoreApplication::setApplicationName(QStringLiteral("CrystalCppIDE"));
    QCoreApplication::setApplicationVersion(QStringLiteral(CRYSTAL_VERSION));

    QString configuration_directory =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configuration_directory.isEmpty()) {
        configuration_directory =
            QDir::current().filePath(QStringLiteral(".crystal"));
    }
    QDir().mkpath(configuration_directory);
    const QString registry_path =
        QDir(configuration_directory).filePath(
            QStringLiteral("toolchains.json"));

#ifdef _WIN32
    const std::filesystem::path native_registry_path(
        registry_path.toStdWString());
#else
    const std::filesystem::path native_registry_path(
        registry_path.toStdString());
#endif
    auto created = crystal::ide::create_workbench_application(
        native_registry_path);
    if (!created) {
        return 1;
    }
    std::shared_ptr<crystal::ide::ApplicationPort> port(std::move(created));
    crystal::ide::gui::MainWindow window(std::move(port));
    window.show();
    return application.exec();
}
