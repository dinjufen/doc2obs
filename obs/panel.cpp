#include "panel-api.hpp"
#include <QAbstractListModel>
#include <QApplication>
#include <QBoxLayout>
#include <QCache>
#include <QDockWidget>
#include <QLabel>
#include <QListView>
#include <QMainWindow>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTimer>
#include <cstring>
#include <memory>
#include <obs-frontend-api.h>
#include <util/config-file.h>

namespace
{
constexpr char dockId[] = "doc2obsThumbnails";
using SourceRef = std::unique_ptr<obs_source_t, decltype(&obs_source_release)>;
struct Selection
{
    obs_source_t *document = nullptr;
    int count = 0;
};
bool selectedItem(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
    auto &s = *static_cast<Selection *>(data);
    auto *source = obs_sceneitem_get_source(item);
    if (obs_sceneitem_selected(item))
    {
        ++s.count;
        if (!std::strcmp(obs_source_get_unversioned_id(source), "doc2obs_source"))
            s.document = source;
    }
    if (obs_sceneitem_is_group(item))
        obs_sceneitem_group_enum_items(item, selectedItem, data);
    return s.count < 2;
}
SourceRef selection()
{
    SourceRef scene(obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene()
                                                               : obs_frontend_get_current_scene(),
                    obs_source_release);
    Selection result;
    if (auto *s = obs_scene_from_source(scene.get()))
        obs_scene_enum_items(s, selectedItem, &result);
    return {result.count == 1 ? obs_source_get_ref(result.document) : nullptr, obs_source_release};
}

class Pages final : public QAbstractListModel
{
    int count_ = 0;
    QCache<int, QIcon> icons{96};

  public:
    explicit Pages(QObject *parent) : QAbstractListModel(parent)
    {
    }
    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : count_;
    }
    QVariant data(const QModelIndex &i, int role) const override
    {
        if (!i.isValid())
            return {};
        if (role == Qt::DisplayRole || role == Qt::AccessibleTextRole)
            return QString("第 %1 页").arg(i.row() + 1);
        if (role == Qt::DecorationRole)
        {
            if (auto *icon = icons.object(i.row()))
                return *icon;
        }
        return {};
    }
    bool cached(int row) const
    {
        return icons.contains(row);
    }
    void resetPages(int count)
    {
        beginResetModel();
        count_ = count;
        icons.clear();
        endResetModel();
    }
    void setImage(int row, const uint8_t *png, size_t size)
    {
        QPixmap image;
        if (size)
            image.loadFromData(png, static_cast<uint>(size), "PNG");
        icons.insert(row, new QIcon(image));
        emit dataChanged(index(row), index(row), {Qt::DecorationRole});
    }
};

constexpr int tileWidth = 156, tileHeight = 112;
class Tile final : public QStyledItemDelegate
{
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return {tileWidth, tileHeight};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &style, const QModelIndex &index) const override
    {
        p->save();
        const QRect area = style.rect.adjusted(4, 3, -4, -3);
        const bool selected = style.state.testFlag(QStyle::State_Selected);
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(Qt::NoPen);
        p->setBrush(style.palette.brush(selected ? QPalette::Highlight : QPalette::AlternateBase));
        p->drawRoundedRect(area, 4, 4);
        const QRect image = area.adjusted(4, 4, -4, -24);
        auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        icon.paint(p, image, Qt::AlignCenter, QIcon::Normal);
        const QRect label(area.left(), image.bottom() + 1, area.width(), area.bottom() - image.bottom());
        p->setPen(style.palette.color(selected ? QPalette::HighlightedText : QPalette::Text));
        p->drawText(label, Qt::AlignCenter, index.data(Qt::DisplayRole).toString());
        p->restore();
    }
};

struct Controls
{
    QPointer<QWidget> bar;
    QPushButton *prev, *next;
    QLabel *position;
    QSpinBox *target;
    QPushButton *go;
};

class Panel final : public QWidget
{
  public:
    explicit Panel(const PanelApi &api) : api(api)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 6, 6, 6);
        fallback = makeControls(true);
        layout->addWidget(fallback.bar);
        description = new QLabel(this);
        description->setWordWrap(true);
        layout->addWidget(description);
        view = new QListView(this);
        view->setObjectName("doc2obsPages");
        view->setAccessibleName("文档缩略图");
        view->setViewMode(QListView::IconMode);
        view->setFlow(QListView::LeftToRight);
        view->setResizeMode(QListView::Adjust);
        view->setMovement(QListView::Static);
        view->setItemDelegate(new Tile(view));
        view->setGridSize({tileWidth, tileHeight});
        view->setIconSize({140, 79});
        view->setUniformItemSizes(true);
        view->setSelectionMode(QAbstractItemView::SingleSelection);
        view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        pages = new Pages(view);
        view->setModel(pages);
        layout->addWidget(view);
        connect(view, &QListView::clicked, this, [this](QModelIndex i) { navigate(Navigation::jump, i.row() + 1); });
        connect(view, &QListView::activated, this, [this](QModelIndex i) {
            if (i.row() + 1 != position.page)
                navigate(Navigation::jump, i.row() + 1);
        });
        setMinimumWidth(185);
        timer.setInterval(150);
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
    }
    void start()
    {
        auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
        auto *context = main->findChild<QWidget *>("contextContainer");
        auto *row = context ? qobject_cast<QBoxLayout *>(context->layout()) : nullptr;
        if (row)
        {
            toolbar = makeControls(false);

            // OBS owns and clears the children of emptySpace. Insert a sibling.
            const int space = row->indexOf(context->findChild<QWidget *>("emptySpace"));
            row->insertWidget(space < 0 ? row->count() : space, toolbar.bar);
            toolbar.bar->hide();
        }
        timer.start();
        refresh();
    }
    ~Panel() override
    {
        delete toolbar.bar.data();
    }

  private:
    const PanelApi api;
    SourceRef bound{nullptr, obs_source_release};
    PanelState status{};
    doc_state position{};
    Controls toolbar{}, fallback{};
    QLabel *description = nullptr;
    QListView *view = nullptr;
    Pages *pages = nullptr;
    QTimer timer;
    int request = 0, requestedRow = -1;
    Controls makeControls(bool wrap)
    {
        Controls c{};
        c.bar = new QWidget;
        auto *outer = new QVBoxLayout(c.bar);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *left = new QHBoxLayout;
        outer->addLayout(left);
        auto *right = left;
        if (wrap)
        {
            right = new QHBoxLayout;
            outer->addLayout(right);
        }
        c.prev = new QPushButton("上一步", c.bar);
        c.next = new QPushButton("下一步", c.bar);
        c.position = new QLabel(c.bar);
        c.position->setObjectName("doc2obsPageNumber");
        c.target = new QSpinBox(c.bar);
        c.target->setRange(1, 1);
        c.target->setAccessibleName("目标页码");
        c.go = new QPushButton("跳转", c.bar);
        left->addWidget(c.prev);
        left->addWidget(c.next);
        left->addWidget(c.position);
        right->addWidget(c.target);
        right->addWidget(c.go);
        connect(c.prev, &QPushButton::clicked, this, [this] { navigate(Navigation::previous); });
        connect(c.next, &QPushButton::clicked, this, [this] { navigate(Navigation::next); });
        connect(c.go, &QPushButton::clicked, this,
                [this, spin = c.target] { navigate(Navigation::jump, spin->value()); });
        for (auto key : {Qt::Key_Return, Qt::Key_Enter})
        {
            auto *enter = new QShortcut(QKeySequence(key), c.target);
            enter->setContext(Qt::WidgetWithChildrenShortcut);
            connect(enter, &QShortcut::activated, this, [this, spin = c.target] {
                spin->interpretText();
                navigate(Navigation::jump, spin->value());
            });
        }
        if (!wrap)
        {
            auto *show = new QPushButton("缩略图", c.bar);
            right->addWidget(show);
            connect(show, &QPushButton::clicked, this, [this] { showDock(); });
        }
        return c;
    }
    void showDock()
    {
        auto *dock = qobject_cast<QDockWidget *>(parentWidget());
        if (dock)
        {
            dock->show();
            dock->raise();
        }
    }
    void navigate(Navigation action, int page = 0)
    {
        auto current = selection();
        if (current && current.get() == bound.get())
            api.navigate(current.get(), status.generation, action, page);
    }
    void sync(Controls &c, bool pageChanged)
    {
        if (!c.bar)
            return;
        bool ready = position.pages > 0;
        c.position->setText(ready ? QString("%1 / %2").arg(position.page).arg(position.pages) : QString("— / —"));
        c.position->setToolTip(QString("当前页 / 总页数 · 本页步骤 %1 / %2").arg(position.step).arg(position.steps));
        c.prev->setEnabled(ready && (position.page > 1 || position.step > 0));
        c.next->setEnabled(ready && !position.at_end);
        c.target->setEnabled(ready);
        c.go->setEnabled(ready);
        c.target->setMaximum(qMax(1, position.pages));
        if (pageChanged)
            c.target->setValue(qMax(1, position.page));
    }
    void refresh()
    {
        auto current = selection();
        const PanelState next = current ? api.state(current.get()) : PanelState{};
        bool changed = current.get() != bound.get() || next.generation != status.generation ||
                       next.position.pages != position.pages;
        bool moved = changed || next.position.page != position.page;
        bound = std::move(current);
        status = next;
        position = next.position;
        if (changed)
        {
            pages->resetPages(position.pages);
            request = 0;
            requestedRow = -1;
        }
        if (toolbar.bar)
            toolbar.bar->setVisible(bool(bound));
        fallback.bar->setVisible(bound && (!toolbar.bar || !toolbar.bar->isVisible()));
        view->setVisible(position.pages > 0);
        if (bound)
        {
            auto *config = obs_frontend_get_user_config();
            if (config && !config_get_bool(config, "Doc2OBS", "DockOffered"))
            {
                if (auto *dock = qobject_cast<QDockWidget *>(parentWidget()))
                    dock->setFloating(false);
                showDock();
                config_set_bool(config, "Doc2OBS", "DockOffered", true);
            }
        }
        QString text;
        if (!bound)
            text = "在来源列表中选中一个本地文档";
        else if (status.failed)
            text = "文档加载失败，请检查源属性和 OBS 日志";
        else if (!status.has_file)
            text = "在源属性中选择文档";
        else if (!position.pages)
            text = "正在加载文档…";
        else
            text = QString::fromUtf8(obs_source_get_name(bound.get()));
        description->setTextFormat(Qt::PlainText);
        description->setText(text);
        sync(toolbar, moved);
        sync(fallback, moved);
        if (moved && position.page > 0)
        {
            const auto index = pages->index(position.page - 1);
            view->setCurrentIndex(index);
            view->scrollTo(index);
        }
        if (!bound || !view->isVisible() || !position.pages)
            return;
        if (request)
        {
            if (!api.take(bound.get(), request, this, [](void *p, const uint8_t *png, size_t n) {
                    auto &panel = *static_cast<Panel *>(p);
                    panel.pages->setImage(panel.requestedRow, png, n);
                }))
                return;
            request = 0;
        }
        // Request only visible tiles, including partially visible rows while scrolling.
        const auto rect = view->viewport()->rect();
        for (int y = 5; y < rect.height(); y += 20)
        {
            for (int x = 8; x < rect.width(); x += 48)
            {
                const auto i = view->indexAt({x, y});
                if (i.isValid() && !pages->cached(i.row()))
                {
                    requestedRow = i.row();
                    request = api.request(bound.get(), status.generation, requestedRow + 1);
                    return;
                }
            }
        }
    }
};
QPointer<Panel> panel;
void frontendEvent(obs_frontend_event event, void *)
{
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING && panel)
        panel->start();
    if (event == OBS_FRONTEND_EVENT_EXIT && panel)
    {
        obs_frontend_remove_event_callback(frontendEvent, nullptr);
        obs_frontend_remove_dock(dockId);
    }
}
} // namespace
extern "C" __declspec(dllexport) void install_document_panel(const PanelApi *api)
{
    if (!obs_frontend_get_main_window())
        return;
    panel = new Panel(*api);
    if (!obs_frontend_add_dock_by_id(dockId, "文档缩略图", panel))
    {
        delete panel.data();
        return;
    }
    obs_frontend_add_event_callback(frontendEvent, nullptr);
}
extern "C" __declspec(dllexport) void remove_document_panel()
{
    if (panel)
    {
        obs_frontend_remove_event_callback(frontendEvent, nullptr);
        obs_frontend_remove_dock(dockId);
    }
}
