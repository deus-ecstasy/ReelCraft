// Top left: media and everything else that can be dragged onto the timeline.
#pragma once
#include "core/Document.h"
#include "engine/Thumbs.h"
#include <QJsonObject>
#include <QListWidget>
#include <QWidget>

class QLineEdit;
class QStackedWidget;
class QButtonGroup;
class QThread;

namespace rc {

// What travels in a drag from the library: {"type": "media|title|shape|color|transition|effect|sfx", ...}
inline const char* const kAssetMime = "application/x-reelcraft-asset";

class AssetGrid : public QListWidget {
    Q_OBJECT
public:
    enum { AssetRole = Qt::UserRole + 1, KeyRole, BadgeRole, MarkRole };
    explicit AssetGrid(QWidget* parent = nullptr);
    QListWidgetItem* add(const QString& name, const QJsonObject& asset, const QString& key = {});
    void setThumb(const QString& key, const QImage& img);
signals:
    void addRequested(const QJsonObject& asset);
    void openRequested(const QJsonObject& asset);       // clicked: show it in the preview
protected:
    void startDrag(Qt::DropActions) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent* e) override;
};

class LibraryPanel : public QWidget {
    Q_OBJECT
public:
    LibraryPanel(Document* doc, Thumbs* thumbs, QWidget* parent = nullptr);
    ~LibraryPanel() override;
    void showPage(const QString& id);

signals:
    void importRequested();
    void filesDropped(const QStringList& paths);
    void addRequested(const QJsonObject& asset);
    void relinkRequested(int mediaId);
    void baked(const QString& key, const QImage& img);  // from the preview thread

protected:
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    QWidget* categoryPage(const QStringList& cats, const std::function<void(AssetGrid*, const QString&)>& fill);
    void rebuildMedia();
    void updateThumbs();
    void mediaMenu(const QPoint& pos);
    void bakePreviews();
    Document* m_doc;
    Thumbs* m_thumbs;
    AssetGrid* m_media = nullptr;
    QWidget* m_empty = nullptr;
    QLineEdit* m_search = nullptr;
    QStackedWidget *m_pages = nullptr, *m_mediaStack = nullptr;
    QButtonGroup* m_tabs = nullptr;
    QStringList m_ids;
    QVector<AssetGrid*> m_grids;
    QHash<QString, QImage> m_baked;
    QVector<MediaItem> m_shown;
    QSet<int> m_usedShown;
    QThread* m_baker = nullptr;
};

}  // namespace rc
