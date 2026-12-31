// Right side: every property of the selected clip or transition.
#pragma once
#include "core/Document.h"
#include "engine/Player.h"
#include <QWidget>
#include <functional>

class QFormLayout;
class QTabBar;
class QStackedWidget;
class QVBoxLayout;

namespace rc {

class PreviewCanvas;

class Inspector : public QWidget {
    Q_OBJECT
public:
    Inspector(Document* doc, Player* player, PreviewCanvas* canvas, QWidget* parent = nullptr);
    void showTab(const QString& name);

private:
    struct NumberSpec {
        QString label;
        double min = 0, max = 100, step = 1;
        int decimals = 0;
        QString suffix;
        double def = 0;
        std::function<double(const Clip&, double local)> get;
        std::function<void(Clip&, qint64 local, double v)> set;
        std::function<Anim*(Clip&)> anim;       // set: the row gets keyframe buttons
    };
    void rebuild();
    void refresh();
    QString signature() const;                  // what the page layout depends on
    QVBoxLayout* page(const QString& title);
    void heading(QVBoxLayout* l, const QString& text);
    void number(QVBoxLayout* l, const NumberSpec& s);
    void check(QVBoxLayout* l, const QString& label, std::function<bool(const Clip&)> get, std::function<void(Clip&, bool)> set);
    void choice(QVBoxLayout* l, const QString& label, const QStringList& names, std::function<int(const Clip&)> get, std::function<void(Clip&, int)> set);
    void color(QVBoxLayout* l, const QString& label, std::function<QColor(const Clip&)> get, std::function<void(Clip&, QColor)> set, bool picker = false);
    // Applies to every selected clip of the same kind.
    void change(const QString& what, const std::function<void(Clip&, qint64 local)>& fn, const QString& merge = {});
    const Clip* clip() const { return m_doc->project().clip(m_doc->primary()); }

    void buildClip(const Clip& c);
    void buildTransition();
    void buildProject();

    Document* m_doc;
    Player* m_player;
    PreviewCanvas* m_canvas;
    QVBoxLayout* m_root;
    QTabBar* m_tabs = nullptr;
    QStackedWidget* m_stack = nullptr;
    QWidget* m_body = nullptr;
    QString m_sig, m_lastTab;
    QVector<std::function<void()>> m_refreshers;
    bool m_updating = false;
};

}  // namespace rc
