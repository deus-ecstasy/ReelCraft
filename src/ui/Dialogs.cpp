#include "ui/Dialogs.h"
#include "ui/Theme.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <cmath>

namespace rc {

const QVector<QPair<QString, QPair<int, int>>>& frameRates() {
    static const QVector<QPair<QString, QPair<int, int>>> r{
        {"23.976", {24000, 1001}}, {"24", {24, 1}}, {"25", {25, 1}}, {"29.97", {30000, 1001}}, {"30", {30, 1}},
        {"50", {50, 1}}, {"59.94", {60000, 1001}}, {"60", {60, 1}}, {"120", {120, 1}}};
    return r;
}
QPair<int, int> nearestRate(double fps) {
    QPair<int, int> best{30, 1};
    double d = 1e9;
    for (const auto& r : frameRates()) {
        double e = std::abs(double(r.second.first) / r.second.second - fps);
        if (e < d) { d = e; best = r.second; }
    }
    return best;
}

// ---------------------------------------------------------------- export
ExportDialog::ExportDialog(Document* doc, Player* player, QWidget* parent) : QDialog(parent), m_doc(doc), m_player(player) {
    setWindowTitle("Export");
    setMinimumWidth(470);
    theme::darkTitleBar(this);
    const Project& p = doc->project();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    m_pages = new QStackedWidget;
    root->addWidget(m_pages);

    // ---- settings
    auto* set = new QWidget;
    auto* form = new QFormLayout(set);
    form->setContentsMargins(0, 0, 0, 0);
    form->setVerticalSpacing(10);
    form->setLabelAlignment(Qt::AlignLeft);
    m_format = new QComboBox;
    for (int i = 0; i < ExportSettings::FormatCount; ++i) m_format->addItem(ExportSettings::formatName(ExportSettings::Format(i)), i);
    form->addRow("Format", m_format);
    m_size = new QComboBox;
    m_size->addItem(QString("Project size (%1 x %2)").arg(p.width).arg(p.height), QSize(p.width, p.height));
    int shorter = std::min(p.width, p.height);
    for (const auto& [name, h] : QVector<QPair<QString, int>>{{"4K", 2160}, {"1440p", 1440}, {"1080p", 1080}, {"720p", 720}, {"480p", 480}, {"360p", 360}}) {
        if (h == shorter) continue;
        double k = double(h) / shorter;
        QSize s(int(std::lround(p.width * k / 2)) * 2, int(std::lround(p.height * k / 2)) * 2);
        m_size->addItem(QString("%1 (%2 x %3)").arg(name).arg(s.width()).arg(s.height()), s);
    }
    form->addRow("Size", m_size);
    m_fps = new QComboBox;
    m_fps->addItem(QString("Project rate (%1)").arg(p.fps(), 0, 'g', 5), QPoint(p.fpsNum, p.fpsDen));
    for (const auto& r : frameRates()) m_fps->addItem(r.first, QPoint(r.second.first, r.second.second));
    form->addRow("Frame rate", m_fps);
    m_quality = new QComboBox;
    m_quality->addItems({"Smaller file", "Recommended", "Best"});
    m_quality->setCurrentIndex(1);
    form->addRow("Quality", m_quality);
    auto* br = new QHBoxLayout;
    m_custom = new QCheckBox("Fixed bitrate");
    m_bitrate = new QSpinBox;
    m_bitrate->setRange(200, 200000);
    m_bitrate->setValue(12000);
    m_bitrate->setSuffix(" kbps");
    m_bitrate->setEnabled(false);
    br->setSpacing(12);
    br->addWidget(m_custom);
    br->addWidget(m_bitrate, 1);
    form->addRow("", br);
    m_audio = new QComboBox;
    for (int k : {96, 128, 192, 256, 320}) m_audio->addItem(QString("%1 kbps").arg(k), k);
    m_audio->setCurrentIndex(2);
    form->addRow("Sound", m_audio);
    m_gpu = new QCheckBox("Use the graphics card (faster)");
    m_gpu->setChecked(true);
    form->addRow("", m_gpu);
    auto* pr = new QHBoxLayout;
    m_path = new QLineEdit;
    auto* browse = new QPushButton("Browse...");
    pr->setSpacing(8);
    pr->addWidget(m_path, 1);
    pr->addWidget(browse);
    form->addRow("Save as", pr);
    m_info = new QLabel;
    m_info->setObjectName("dim");
    form->addRow("", m_info);
    auto* buttons = new QHBoxLayout;
    auto* close = new QPushButton("Cancel");
    m_go = new QPushButton("Export");
    m_go->setObjectName("primary");
    m_go->setDefault(true);
    buttons->setSpacing(8);
    buttons->setContentsMargins(0, 8, 0, 0);
    buttons->addStretch();
    buttons->addWidget(close);
    buttons->addWidget(m_go);
    form->addRow(buttons);
    m_pages->addWidget(set);

    // ---- progress and result
    auto* prog = new QWidget;
    auto* pl = new QVBoxLayout(prog);
    pl->setSpacing(12);
    m_result = new QLabel("Exporting...");
    m_result->setWordWrap(true);
    m_result->setStyleSheet("font-size:15px;font-weight:600;");
    m_bar = new QProgressBar;
    m_bar->setRange(0, 1000);
    m_status = new QLabel;
    m_status->setObjectName("dim");
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pl->addStretch();
    pl->addWidget(m_result);
    pl->addWidget(m_bar);
    pl->addWidget(m_status);
    pl->addStretch();
    auto* pb = new QHBoxLayout;
    m_folder = new QPushButton("Show in folder");
    m_open = new QPushButton("Play");
    m_cancel = new QPushButton("Cancel");
    pb->setSpacing(8);
    pb->addStretch();
    pb->addWidget(m_folder);
    pb->addWidget(m_open);
    pb->addWidget(m_cancel);
    pl->addLayout(pb);
    m_pages->addWidget(prog);

    QString dir = QSettings().value("exportDir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
    m_path->setText(QDir::toNativeSeparators(dir + "/" + doc->displayName() + ".mp4"));

    connect(close, &QPushButton::clicked, this, &ExportDialog::reject);
    connect(m_go, &QPushButton::clicked, this, &ExportDialog::begin);
    connect(m_cancel, &QPushButton::clicked, this, &ExportDialog::reject);
    connect(m_custom, &QCheckBox::toggled, this, [this](bool on) { m_bitrate->setEnabled(on); m_quality->setEnabled(!on); updateEstimate(); });
    connect(m_format, &QComboBox::currentIndexChanged, this, &ExportDialog::formatChanged);
    for (auto* c : {m_size, m_fps, m_quality, m_audio}) connect(c, &QComboBox::currentIndexChanged, this, &ExportDialog::updateEstimate);
    connect(m_bitrate, &QSpinBox::valueChanged, this, &ExportDialog::updateEstimate);
    connect(browse, &QPushButton::clicked, this, [this] {
        QString ext = ExportSettings::extension(settings().format);
        QString f = QFileDialog::getSaveFileName(this, "Save video as", m_path->text(), QString("%1 file (*.%2)").arg(ext.toUpper(), ext), nullptr, QFileDialog::DontConfirmOverwrite);
        if (!f.isEmpty()) m_path->setText(QDir::toNativeSeparators(f));
    });
    connect(m_folder, &QPushButton::clicked, this, [this] { QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(m_written)}); });
    connect(m_open, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(m_written)); });
    connect(&m_exporter, &Exporter::progress, this, [this](double f, double fps, double left) {
        m_bar->setValue(int(f * 1000));
        m_status->setText(QString("%1%   %2 frames per second%3").arg(int(f * 100)).arg(fps, 0, 'f', 0).arg(left >= 0 ? "   about " + durationText(left) + " left" : ""));
    });
    connect(&m_exporter, &Exporter::finished, this, &ExportDialog::done_);
    formatChanged();
}
ExportSettings ExportDialog::settings() const {
    ExportSettings s;
    s.format = ExportSettings::Format(m_format->currentData().toInt());
    QSize z = m_size->currentData().toSize();
    s.width = z.width();
    s.height = z.height();
    QPoint r = m_fps->currentData().toPoint();
    s.fpsNum = r.x();
    s.fpsDen = r.y();
    s.quality = m_quality->currentIndex();
    s.bitrateKbps = m_custom->isChecked() && m_custom->isEnabled() ? m_bitrate->value() : 0;
    s.audioKbps = m_audio->currentData().toInt();
    s.hardware = m_gpu->isChecked() && m_gpu->isEnabled();
    s.path = QDir::fromNativeSeparators(m_path->text().trimmed());
    return s;
}
void ExportDialog::formatChanged() {
    auto f = ExportSettings::Format(m_format->currentData().toInt());
    bool v = ExportSettings::hasVideo(f), rated = v && f != ExportSettings::GIF && f != ExportSettings::MOV_PRORES;
    m_size->setEnabled(v);
    m_fps->setEnabled(v);
    m_quality->setEnabled(v && f != ExportSettings::GIF && !m_custom->isChecked());
    m_custom->setEnabled(rated);
    m_bitrate->setEnabled(rated && m_custom->isChecked());
    m_audio->setEnabled(ExportSettings::hasAudio(f) && f != ExportSettings::WAV && f != ExportSettings::MOV_PRORES);
    if (f == ExportSettings::GIF && m_size->currentIndex() == 0) {      // a full HD GIF is enormous
        for (int i = 0; i < m_size->count(); ++i) if (m_size->itemText(i).startsWith("480p")) m_size->setCurrentIndex(i);
    }
    QString path = m_path->text(), ext = ExportSettings::extension(f);
    int dot = int(path.lastIndexOf('.')), slash = int(std::max(path.lastIndexOf('\\'), path.lastIndexOf('/')));
    if (dot > slash) path = path.left(dot);
    m_path->setText(path + "." + ext);
    // Finding a working hardware encoder takes a moment, so it's done off the UI thread.
    bool could = f == ExportSettings::MP4_H264 || f == ExportSettings::MP4_HEVC;
    m_gpu->setEnabled(false);
    m_gpu->setText("Use the graphics card (faster)");
    if (could) {
        QPointer<ExportDialog> self(this);
        QThreadPool::globalInstance()->start([self, f] {
            QString enc = hardwareEncoder(f);
            QMetaObject::invokeMethod(qApp, [self, f, enc] {
                if (!self || self->m_format->currentData().toInt() != f) return;
                self->m_gpu->setEnabled(!enc.isEmpty());
                if (enc.isEmpty()) self->m_gpu->setText("No usable graphics card encoder was found");
                self->updateEstimate();
            }, Qt::QueuedConnection);
        });
    }
    updateEstimate();
}
void ExportDialog::updateEstimate() {
    const Project& p = m_doc->project();
    double mb = estimateBytes(p, settings()) / 1e6;
    m_info->setText(QString("Length %1, roughly %2").arg(durationText(p.toSeconds(p.duration())), mb >= 1000 ? QString::number(mb / 1000, 'f', 1) + " GB" : QString::number(std::max(0.1, mb), 'f', mb < 10 ? 1 : 0) + " MB"));
}
void ExportDialog::begin() {
    ExportSettings s = settings();
    QFileInfo fi(s.path);
    if (s.path.isEmpty() || fi.fileName().isEmpty()) return;
    if (!QDir().mkpath(fi.absolutePath())) {
        QMessageBox::warning(this, "Export", "That folder can't be created.");
        return;
    }
    // Never write over a file the project is using.
    for (const auto& m : m_doc->project().media)
        if (QFileInfo(m.path) == fi) {
            QMessageBox::warning(this, "Export", "This file is used in the project. Please choose another name.");
            return;
        }
    if (fi.exists() && QMessageBox::question(this, "Export", fi.fileName() + " already exists. Replace it?") != QMessageBox::Yes) return;
    QSettings().setValue("exportDir", fi.absolutePath());
    m_written = fi.absoluteFilePath();
    m_pages->setCurrentIndex(1);
    m_result->setText("Exporting " + fi.fileName());
    m_status->clear();
    m_bar->setValue(0);
    m_bar->show();
    m_folder->hide();
    m_open->hide();
    m_cancel->setText("Cancel");
    m_cancel->setEnabled(true);
    m_player->setSuspended(true);
    m_exporter.start(m_doc->snapshot(), s);
}
void ExportDialog::done_(bool ok, const QString& message) {
    m_player->setSuspended(false);
    m_bar->setVisible(ok);
    if (!ok && message == "cancelled") {
        m_pages->setCurrentIndex(0);
        return;
    }
    m_bar->setValue(1000);
    m_result->setText(ok ? "Your video is ready" : "The export did not finish");
    m_status->setText(ok ? QString("%1\n%2 MB, encoder: %3").arg(QDir::toNativeSeparators(m_written)).arg(QFileInfo(m_written).size() / 1e6, 0, 'f', 1).arg(message) : message);
    m_folder->setVisible(ok);
    m_open->setVisible(ok);
    m_cancel->setText("Close");
    m_cancel->setEnabled(true);
}
void ExportDialog::reject() {
    if (m_exporter.running()) {
        m_exporter.cancel();
        m_cancel->setEnabled(false);
        m_status->setText("Stopping...");
        return;
    }
    QDialog::reject();
}

// ---------------------------------------------------------------- project settings
ProjectDialog::ProjectDialog(const Project& p, QWidget* parent) : QDialog(parent) {
    setWindowTitle("Project settings");
    theme::darkTitleBar(this);
    auto* form = new QFormLayout(this);
    form->setContentsMargins(18, 16, 18, 16);
    form->setVerticalSpacing(10);
    m_preset = new QComboBox;
    const QVector<QPair<QString, QSize>> presets{{"Widescreen 16:9 - 1080p", {1920, 1080}}, {"Widescreen 16:9 - 4K", {3840, 2160}}, {"Widescreen 16:9 - 720p", {1280, 720}},
        {"Vertical 9:16 (Shorts, Reels, TikTok)", {1080, 1920}}, {"Square 1:1", {1080, 1080}}, {"Portrait 4:5", {1080, 1350}}, {"Classic 4:3", {1440, 1080}}, {"Cinema 21:9", {2560, 1080}}, {"Custom", {}}};
    int cur = int(presets.size()) - 1;
    for (int i = 0; i < presets.size(); ++i) {
        m_preset->addItem(presets[i].first, presets[i].second);
        if (presets[i].second == QSize(p.width, p.height)) cur = i;
    }
    form->addRow("Shape", m_preset);
    auto* sr = new QHBoxLayout;
    m_w = new QSpinBox;
    m_h = new QSpinBox;
    for (auto* s : {m_w, m_h}) { s->setRange(64, 8192); s->setSingleStep(2); }
    m_w->setValue(p.width);
    m_h->setValue(p.height);
    sr->setSpacing(8);
    sr->addWidget(m_w, 1);
    sr->addWidget(new QLabel("x"));
    sr->addWidget(m_h, 1);
    form->addRow("Size", sr);
    m_fps = new QComboBox;
    for (const auto& r : frameRates()) {
        m_fps->addItem(r.first + " fps", QPoint(r.second.first, r.second.second));
        if (r.second.first * qint64(p.fpsDen) == p.fpsNum * qint64(r.second.second)) m_fps->setCurrentIndex(m_fps->count() - 1);
    }
    form->addRow("Frame rate", m_fps);
    m_preset->setCurrentIndex(cur);
    connect(m_preset, &QComboBox::currentIndexChanged, this, [this] {
        QSize s = m_preset->currentData().toSize();
        if (s.isEmpty()) return;
        m_w->setValue(s.width());
        m_h->setValue(s.height());
    });
    auto* b = new QHBoxLayout;
    auto* no = new QPushButton("Cancel");
    auto* ok = new QPushButton("OK");
    ok->setObjectName("primary");
    ok->setDefault(true);
    b->setSpacing(8);
    b->setContentsMargins(0, 8, 0, 0);
    b->addStretch();
    b->addWidget(no);
    b->addWidget(ok);
    form->addRow(b);
    connect(no, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, &QDialog::accept);
}
void ProjectDialog::apply(Project& p) const {
    p.width = m_w->value() & ~1;
    p.height = m_h->value() & ~1;
    QPoint r = m_fps->currentData().toPoint();
    if (r.x() * qint64(p.fpsDen) != p.fpsNum * qint64(r.y())) edit::changeFps(p, r.x(), r.y());
}

// ---------------------------------------------------------------- voice-over
VoiceDialog::VoiceDialog(Document* doc, Player* player, QWidget* parent) : QDialog(parent), m_doc(doc), m_player(player) {
    setWindowTitle("Record voice-over");
    theme::darkTitleBar(this);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(20, 18, 20, 18);
    l->setSpacing(12);
    m_label = new QLabel("Your video plays while you speak. The recording starts at the playhead.\nWear headphones so the video's sound isn't recorded too.");
    m_label->setObjectName("dim");
    m_level = new QProgressBar;
    m_level->setRange(0, 100);
    m_btn = new QPushButton(theme::icon("mic", QColor("#1a100b")), "Start recording");
    m_btn->setObjectName("primary");
    l->addWidget(m_label);
    l->addWidget(m_level);
    l->addWidget(m_btn, 0, Qt::AlignCenter);
    connect(m_btn, &QPushButton::clicked, this, &VoiceDialog::toggle);
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] {
        if (!m_rec.recording()) { m_level->setValue(0); return; }
        m_level->setValue(int(std::sqrt(m_rec.level()) * 100));
        if (m_rec.failed()) toggle();
    });
    t->start(50);
}
void VoiceDialog::toggle() {
    if (!m_rec.recording()) {
        QString base = m_doc->path().isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + "/ReelCraft" : QFileInfo(m_doc->path()).absolutePath();
        QDir().mkpath(base + "/Recordings");
        m_path = base + "/Recordings/Voice " + QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss") + ".wav";
        m_start = m_player->position();
        m_rec.start(m_path);
        m_player->play();
        m_btn->setText("Stop");
        return;
    }
    m_player->pause();
    bool ok = m_rec.stop();
    m_btn->setText("Start recording");
    if (ok) {
        emit recorded(m_path, m_start);
        accept();
    } else {
        QString why = m_rec.error();
        QMessageBox::warning(this, "Voice-over", why.isEmpty() ? "Nothing was recorded." : why);
    }
}
void VoiceDialog::reject() {
    if (m_rec.recording()) { toggle(); return; }     // closing keeps what was said so far
    QDialog::reject();
}

}  // namespace rc
