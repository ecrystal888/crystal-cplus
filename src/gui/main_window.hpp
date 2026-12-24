#pragma once

#include "crystal/ide/application_contracts.hpp"

#include <QMainWindow>

#include <filesystem>
#include <memory>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QTimer;

namespace crystal::ide::gui {

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(
        std::shared_ptr<ApplicationPort> application,
        QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void build_ui();
    void choose_source();
    void refresh_toolchains();
    void compile_and_run();
    void cancel_task();
    void poll_tasks();
    void finish_task(const ApplicationTaskOutcome& outcome);

    [[nodiscard]] bool load_file(
        const std::filesystem::path& path,
        QString& error,
        bool select_source);
    void show_diagnostics(const std::vector<Diagnostic>& diagnostics);
    void jump_to_diagnostic(int row);
    void append_output(const ApplicationOutputEvent& event);
    void set_busy(bool busy);
    void apply_toolchain_catalog(
        Result<ApplicationToolchainCatalog> catalog);

    std::shared_ptr<ApplicationPort> application_;
    std::filesystem::path selected_source_;
    TaskId active_task_{0};
    bool refreshing_{false};

    QLineEdit* source_path_{nullptr};
    QComboBox* toolchain_combo_{nullptr};
    QComboBox* configuration_combo_{nullptr};
    QPushButton* browse_button_{nullptr};
    QPushButton* refresh_button_{nullptr};
    QPushButton* run_button_{nullptr};
    QPushButton* cancel_button_{nullptr};
    QPlainTextEdit* editor_{nullptr};
    QPlainTextEdit* output_{nullptr};
    QTableWidget* diagnostics_{nullptr};
    QLabel* status_label_{nullptr};
    QProgressBar* progress_{nullptr};
    QTimer* poll_timer_{nullptr};
};

}  // namespace crystal::ide::gui
