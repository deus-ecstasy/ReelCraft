// Export, project settings, voice-over, missing files.
#pragma once
#include "core/Document.h"
#include "engine/AudioDevice.h"
#include "engine/Exporter.h"
#include "engine/Player.h"
#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStackedWidget;

namespace rc {

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(Document* doc, Player* player, QWidget* parent = nullptr);
    ExportSettings settings() const;

protected:
    void reject() override;

private:
    void formatChanged();
    void updateEstimate();
    void begin();
    void done_(bool ok, const QString& message);
    Document* m_doc;
    Player* m_player;
    Exporter m_exporter;
    QStackedWidget* m_pages;
    QLineEdit* m_path;
    QComboBox *m_format, *m_size, *m_fps, *m_quality;
    QCheckBox *m_custom, *m_gpu;
    QSpinBox* m_bitrate;
    QComboBox* m_audio;
    QLabel *m_info, *m_status, *m_result;
    QProgressBar* m_bar;
    QPushButton *m_go, *m_cancel, *m_open, *m_folder;
    QString m_written;
};

class ProjectDialog : public QDialog {
    Q_OBJECT
public:
    ProjectDialog(const Project& p, QWidget* parent = nullptr);
    void apply(Project& p) const;
private:
    QComboBox *m_preset, *m_fps;
    QSpinBox *m_w, *m_h;
};

class VoiceDialog : public QDialog {
    Q_OBJECT
public:
    VoiceDialog(Document* doc, Player* player, QWidget* parent = nullptr);
signals:
    void recorded(const QString& path, qint64 frame);
protected:
    void reject() override;
private:
    void toggle();
    Document* m_doc;
    Player* m_player;
    AudioRecorder m_rec;
    QPushButton* m_btn;
    QLabel* m_label;
    QProgressBar* m_level;
    QString m_path;
    qint64 m_start = 0;
};

const QVector<QPair<QString, QPair<int, int>>>& frameRates();   // name, num/den
QPair<int, int> nearestRate(double fps);                        // e.g. 29.97 -> 30000/1001

}  // namespace rc
