#include "core/Document.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace rc {

Document::Document(QObject* parent) : QObject(parent), m_p(std::make_shared<Project>(Project::createEmpty())), m_saved(m_p) {}

void Document::set(ProjectPtr p) {
    m_p = std::move(p);
    m_dirty = m_p != m_saved && !(*m_p == *m_saved);
    pruneSelection();
    emit changed();
    emit stateChanged();
}

void Document::edit(const QString& name, const std::function<void(Project&)>& fn, const QString& mergeKey) {
    auto next = std::make_shared<Project>(*m_p);
    fn(*next);
    if (*next == *m_p) return;
    bool merge = !mergeKey.isEmpty() && mergeKey == m_mergeKey && !m_undo.isEmpty();
    if (!merge) {
        m_undo.append({name, m_p});
        if (m_undo.size() > 200) m_undo.removeFirst();
    }
    m_redo.clear();
    m_mergeKey = mergeKey;
    set(next);
}
void Document::undo() {
    if (m_undo.isEmpty()) return;
    Step s = m_undo.takeLast();
    m_redo.append({s.name, m_p});
    m_mergeKey.clear();
    set(s.project);
}
void Document::redo() {
    if (m_redo.isEmpty()) return;
    Step s = m_redo.takeLast();
    m_undo.append({s.name, m_p});
    m_mergeKey.clear();
    set(s.project);
}

void Document::select(const QSet<int>& ids) {
    if (ids == m_sel && !m_trOwner) return;
    m_sel = ids;
    m_trOwner = 0;
    if (!m_sel.contains(m_primary)) m_primary = 0;
    if (!m_primary) {
        // The first selected clip in timeline order.
        qint64 best = -1;
        for (const auto& t : m_p->tracks)
            for (const auto& c : t.clips)
                if (m_sel.contains(c.id) && (best < 0 || c.start < best)) { best = c.start; m_primary = c.id; }
    }
    m_mergeKey.clear();
    emit selectionChanged();
}
void Document::selectTransition(int owner, bool atEnd) {
    m_sel.clear();
    m_primary = 0;
    m_trOwner = owner;
    m_trAtEnd = atEnd;
    m_mergeKey.clear();
    emit selectionChanged();
}
void Document::pruneSelection() {
    bool changedSel = false;
    for (auto it = m_sel.begin(); it != m_sel.end();) {
        if (m_p->clip(*it)) ++it;
        else { it = m_sel.erase(it); changedSel = true; }
    }
    if (m_primary && !m_sel.contains(m_primary)) { m_primary = m_sel.isEmpty() ? 0 : *m_sel.begin(); changedSel = true; }
    if (m_trOwner) {
        const Clip* c = m_p->clip(m_trOwner);
        if (!c || !(m_trAtEnd ? c->transOut : c->transIn).valid()) { m_trOwner = 0; changedSel = true; }
    }
    if (changedSel) emit selectionChanged();
}

QString Document::displayName() const { return m_path.isEmpty() ? "Untitled" : QFileInfo(m_path).completeBaseName(); }

void Document::reset(const Project& p, const QString& path) {
    m_undo.clear();
    m_redo.clear();
    m_mergeKey.clear();
    m_path = path;
    m_sel.clear();
    m_primary = m_trOwner = 0;
    m_p = m_saved = std::make_shared<Project>(p);
    m_dirty = false;
    emit selectionChanged();
    emit changed();
    emit stateChanged();
}
bool Document::load(const QString& path, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    QJsonParseError pe;
    QJsonDocument d = QJsonDocument::fromJson(f.readAll(), &pe);
    if (d.isNull()) {
        if (error) *error = "The project file is damaged: " + pe.errorString();
        return false;
    }
    QString err;
    Project p = Project::fromJson(d.object(), QFileInfo(path).absolutePath(), &err);
    if (!err.isEmpty()) {
        if (error) *error = err;
        return false;
    }
    reset(p, path);
    return true;
}
bool Document::saveCopy(const QString& path, QString* error) const {
    // QSaveFile writes beside the target and swaps it in, so a crash never leaves half a project.
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(m_p->toJson(QFileInfo(path).absolutePath())).toJson());
    if (!f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    return true;
}
bool Document::save(const QString& path, QString* error) {
    if (!saveCopy(path, error)) return false;
    bool renamed = path != m_path;
    m_path = path;
    m_saved = m_p;
    m_dirty = false;
    if (renamed) emit changed();        // the name is shown in more places than the title bar
    emit stateChanged();
    return true;
}
void Document::restore(const Project& p, const QString& originalPath) {
    reset(p, originalPath);
    m_saved = std::make_shared<Project>();
    m_dirty = true;
    emit stateChanged();
}

}  // namespace rc
