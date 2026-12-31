// The open project plus undo history, selection and file handling. Lives on the UI thread.
#pragma once
#include "core/Edit.h"
#include "core/Model.h"
#include <QObject>
#include <functional>

namespace rc {

class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(QObject* parent = nullptr);

    const Project& project() const { return *m_p; }
    ProjectPtr snapshot() const { return m_p; }

    // Runs `fn` on a copy and records one undo step if anything changed. Edits that follow each
    // other with the same non-empty mergeKey (a slider being dragged) collapse into one step.
    void edit(const QString& name, const std::function<void(Project&)>& fn, const QString& mergeKey = {});
    void endMerge() { m_mergeKey.clear(); }
    void undo();
    void redo();
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QString undoName() const { return canUndo() ? m_undo.last().name : QString(); }
    QString redoName() const { return canRedo() ? m_redo.last().name : QString(); }

    // selection: clips, or one transition
    const QSet<int>& selection() const { return m_sel; }
    void select(const QSet<int>& ids);
    int primary() const { return m_primary; }           // the clip the inspector shows, or 0
    void selectTransition(int ownerClip, bool atEnd);
    int transitionOwner() const { return m_trOwner; }   // 0 = none selected
    bool transitionAtEnd() const { return m_trAtEnd; }

    // files
    QString path() const { return m_path; }
    QString displayName() const;
    bool dirty() const { return m_dirty; }
    void reset(const Project& p = Project::createEmpty(), const QString& path = {});
    bool load(const QString& path, QString* error);
    bool save(const QString& path, QString* error);
    bool saveCopy(const QString& path, QString* error) const;   // autosave: path and dirty flag untouched
    void restore(const Project& p, const QString& originalPath); // from an autosave; counts as unsaved

signals:
    void changed();
    void selectionChanged();
    void stateChanged();        // title, dirty flag, undo availability

private:
    struct Step { QString name; ProjectPtr project; };
    void set(ProjectPtr p);
    void pruneSelection();
    ProjectPtr m_p;
    QVector<Step> m_undo, m_redo;
    QString m_mergeKey, m_path;
    bool m_dirty = false;
    ProjectPtr m_saved;
    QSet<int> m_sel;
    int m_primary = 0, m_trOwner = 0;
    bool m_trAtEnd = false;
};

}  // namespace rc
