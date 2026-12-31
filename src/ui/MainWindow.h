#pragma once
#include "core/Document.h"
#include "engine/Player.h"
#include "engine/Thumbs.h"
#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <memory>

class QLabel;
class QLockFile;
class QSlider;
class QSplitter;

namespace rc {

class LibraryPanel;
class PreviewPanel;
class Inspector;
class Timeline;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    Document* document() { return &m_doc; }
    Player* player() { return &m_player; }
    Timeline* timeline() { return m_timeline; }
    LibraryPanel* library() { return m_library; }
    PreviewPanel* preview() { return m_preview; }
    Inspector* inspector() { return m_inspector; }

    bool openProject(const QString& path);
    // Reads the files in the background, adds the good ones and passes their ids on.
    void importFiles(const QStringList& paths, std::function<void(QVector<int>)> then = {});
    bool addAsset(const QJsonObject& asset, int track = -1, qint64 frame = -1, int clipId = 0, bool atEnd = false);
    void offerRestore();                    // after a crash
    void autosave();                        // every 20 seconds, and after saving
    // Asked when the first clip doesn't match the project; replaced in tests.
    std::function<bool(const MediaItem&)> askMatch;

protected:
    void closeEvent(QCloseEvent*) override;

private:
    void buildMenus();
    QWidget* buildToolbar();
    bool placeAsset(Project& p, const QJsonObject& asset, int track, qint64 frame, int clipId, bool atEnd);
    void matchProject(const MediaItem& m);
    bool maybeSave();
    bool save(bool as);
    void newProject();
    void importDialog();
    void importSubtitles();
    void exportSubtitles();
    void exportVideo();
    void projectSettings();
    void recordVoice();
    void relink(int mediaId);
    void checkMissing();
    void updateTitle();
    void addRecent(const QString& path);
    void note(const QString& text);

    Document m_doc;
    Thumbs m_thumbs;
    Player m_player;
    LibraryPanel* m_library;
    PreviewPanel* m_preview;
    Inspector* m_inspector;
    Timeline* m_timeline;
    QSplitter *m_top, *m_main;
    QSlider* m_zoom = nullptr;
    QLabel* m_note = nullptr;
    QMenu* m_recent = nullptr;
    QHash<QString, MediaItem> m_sfx;
    std::unique_ptr<QLockFile> m_lock;
    QString m_autosave;
    ProjectPtr m_autosaved;
    int m_importing = 0;
};

}  // namespace rc
