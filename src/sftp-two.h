#pragma once
// SFTP in a window of its own, as in FileZilla: the files of this computer on the left, those of the server on the
// right (an SftpPanel of the same session), the transfer queue across the bottom. Files go from one side to the
// other with the Upload and Download buttons, the context menus, or by dragging them across.
#include "sftp-panel.h"
#include <QFileSystemModel>

// Translated column titles (Qt's own are not installed) and drags that only ever copy.
class LocalFiles : public QFileSystemModel
{
public:
    using QFileSystemModel::QFileSystemModel;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        static const char *const titles[] = {N("Name"), N("Size"), N("Type"), N("Last modified")};
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole && section >= 0 && section < 4)
            return L(titles[section]);
        return QFileSystemModel::headerData(section, orientation, role);
    }
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }
};

// One folder of this computer at a time, kept up to date by the model's own watcher.
class LocalPane : public QWidget
{
    LocalFiles *model = new LocalFiles(this);
    QTreeView *files = new QTreeView;
    QLineEdit *path = new QLineEdit;
    QString current; // "" on Windows: the drives
    QStringList backStack, forwardStack;
    QAction *backAction = nullptr, *forwardAction = nullptr, *uploadAction = nullptr, *newFolderAction = nullptr,
            *deleteAction = nullptr, *renameAction = nullptr;
    Texts texts;

    void enter(const QString &folder)
    {
        current = folder;
        files->setRootIndex(model->setRootPath(folder));
        path->setText(QDir::toNativeSeparators(folder));
        backAction->setEnabled(!backStack.isEmpty());
        forwardAction->setEnabled(!forwardStack.isEmpty());
        newFolderAction->setEnabled(!folder.isEmpty());
        if (!folder.isEmpty())
            QSettings().setValue("sftp/localFolder", folder);
    }
    void goHistory(QStringList &from, QStringList &to)
    {
        if (from.isEmpty())
            return;
        to << current;
        enter(from.takeLast());
    }

public:
    std::function<void(const QStringList &)> upload; // the selected files and folders, to the server
    // Rows dragged here from the server's list (dragSource) are downloaded into the folder shown.
    QPointer<QObject> dragSource;
    std::function<void()> download;

    QString folder() const { return current; }
    QTreeView *view() const { return files; }
    QStringList selected() const
    {
        QStringList paths;
        for (const auto &index : files->selectionModel()->selectedRows())
            paths << model->filePath(index);
        return paths;
    }
    // False when it is not a folder that exists (the one shown stays).
    bool go(const QString &folder)
    {
        const auto clean = folder.trimmed().isEmpty() ? QString() : QDir::cleanPath(QDir(folder.trimmed()).absolutePath());
#ifndef Q_OS_WIN
        if (clean.isEmpty())
            return false; // no list of drives above "/"
#endif
        if (!clean.isEmpty() && !QFileInfo(clean).isDir())
        {
            path->setText(QDir::toNativeSeparators(current));
            return false;
        }
        if (clean != current)
        {
            backStack << current;
            forwardStack.clear();
        }
        enter(clean);
        return true;
    }
    void up()
    {
        if (current.isEmpty())
            return;
        QDir dir(current);
        go(dir.isRoot() ? QString() : (dir.cdUp(), dir.absolutePath()));
    }
    void retranslate()
    {
        texts.apply();
        emit model->headerDataChanged(Qt::Horizontal, 0, 3);
    }

    explicit LocalPane(QWidget *parent = nullptr) : QWidget(parent)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);
        auto *bar = new QToolBar;
        bar->setIconSize(QSize(18, 18));
        bar->setObjectName("sftpTools");
        layout->addWidget(bar);
        auto action = [&](const QString &name, const char *tip, auto slot, QKeySequence key = {})
        {
            auto *a = bar->addAction(icon(name), QString());
            texts.text(a, tip);
            texts.tip(a, tip);
            a->setShortcut(key);
            a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            connect(a, &QAction::triggered, this, slot);
            files->addAction(a);
            return a;
        };
        backAction = action("back", N("Back"), [this] { goHistory(backStack, forwardStack); }, QKeySequence::Back);
        forwardAction = action("forward", N("Forward"), [this] { goHistory(forwardStack, backStack); }, QKeySequence::Forward);
        action("parent", N("Parent directory"), [this] { up(); }, Qt::Key_Backspace);
        uploadAction = action("upload", N("Upload files"),
                              [this]
                              {
                                  if (const auto paths = selected(); upload && !paths.isEmpty())
                                      upload(paths);
                              });
        newFolderAction = action("newfolder", N("Create new directory"),
                                 [this]
                                 {
                                     auto name = L("New folder");
                                     for (int n = 2; QFileInfo::exists(QDir(current).filePath(name)); ++n)
                                         name = L("New folder") + " " + QString::number(n);
                                     const auto index = model->mkdir(files->rootIndex(), name);
                                     if (!index.isValid())
                                     {
                                         QMessageBox::warning(this, L("Create new directory"),
                                                              L("Cannot create the local folder %1.")
                                                                  .arg(QDir::toNativeSeparators(QDir(current).filePath(name))));
                                         return;
                                     }
                                     // Named in place, as in Explorer or Finder.
                                     files->setCurrentIndex(index);
                                     files->scrollTo(index);
                                     files->edit(index);
                                 });
        deleteAction = action(
            "delete", N("Delete selected files"),
            [this]
            {
                const auto paths = selected();
                QStringList names;
                for (const auto &file : paths)
                    names << QFileInfo(file).fileName();
                if (paths.isEmpty() ||
                    QMessageBox::question(this, L("Delete"),
                                          L("Delete %1 selected item(s)? Folders are deleted with all their contents.")
                                              .append("\n%2")
                                              .arg(paths.size())
                                              .arg(names.mid(0, 10).join('\n'))) != QMessageBox::Yes)
                    return;
                // To the trash, never erased: what it refuses (a network drive...) stays and is told.
                QStringList kept;
                for (const auto &file : paths)
                {
                    if (QFile item(file); !item.moveToTrash())
                        kept << L("Cannot write %1: %2").arg(QDir::toNativeSeparators(file), item.errorString());
                }
                if (!kept.isEmpty())
                    QMessageBox::warning(this, L("Delete"), kept.join('\n'));
            },
            Qt::Key_Delete);
        renameAction = action(
            "rename", N("Rename"),
            [this]
            {
                if (const auto rows = files->selectionModel()->selectedRows(); rows.size() == 1)
                    files->edit(rows[0]);
            },
            Qt::Key_F2);

        texts.bind(path, &QWidget::setAccessibleName, N("Local"));
        path->setObjectName("sftpPath");
        connect(path, &QLineEdit::returnPressed, this, [this] { go(path->text()); });
        layout->addWidget(path);

        model->setReadOnly(false); // Rename edits the name in place
        auto shown = QDir::AllEntries | QDir::NoDotAndDotDot;
        if (QSettings().value("sftp/showHidden", true).toBool()) // the eye of the remote list
            shown |= QDir::Hidden;
        model->setFilter(shown);
        files->setModel(model);
        files->setRootIsDecorated(false);
        files->setItemsExpandable(false);
        files->setEditTriggers(QAbstractItemView::NoEditTriggers); // a double click opens
        files->setSelectionMode(QAbstractItemView::ExtendedSelection);
        files->setUniformRowHeights(true);
        files->setIconSize(QSize(16, 16));
        files->setSortingEnabled(true);
        files->sortByColumn(0, Qt::AscendingOrder);
        files->setColumnHidden(2, true); // Type
        files->setColumnWidth(0, 190);
        files->setColumnWidth(1, 70);
        rememberColumnWidths(files, "sftp/localColumns");
        files->setDragEnabled(true); // onto the server's list: uploaded there
        files->setAcceptDrops(true);
        files->viewport()->installEventFilter(this);
        connect(files, &QTreeView::activated, this,
                [this](const QModelIndex &index)
                {
                    const auto file = model->filePath(index);
                    if (model->isDir(index))
                        go(file);
                    else
                        QDesktopServices::openUrl(QUrl::fromLocalFile(file));
                });
        files->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(files, &QWidget::customContextMenuRequested, this,
                [this](const QPoint &at)
                {
                    QMenu menu(this);
                    if (files->indexAt(at).isValid())
                        menu.addActions({uploadAction, deleteAction, renameAction});
                    else
                        files->clearSelection();
                    menu.addAction(newFolderAction);
                    menu.exec(files->viewport()->mapToGlobal(at));
                });
        layout->addWidget(files, 1);

        const auto last = QSettings().value("sftp/localFolder").toString();
        enter(!last.isEmpty() && QFileInfo(last).isDir() ? last : QDir::homePath());
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        const auto type = event->type();
        if (watched != files->viewport() || (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop))
            return QWidget::eventFilter(watched, event);
        // Only rows of the server's list land here, and its own queue downloads them. The data of that drag is never
        // read: reading it downloads the files to a temporary folder first (SftpDragData, made for other programs).
        auto *drop = static_cast<QDropEvent *>(event);
        if (!dragSource || drop->source() != dragSource || current.isEmpty())
        {
            event->ignore();
            return true;
        }
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        if (type == QEvent::Drop) // once the drag has returned
            QTimer::singleShot(0, this,
                               [this]
                               {
                                   if (download)
                                       download();
                               });
        return true;
    }
};

// A dialog for the window background of the appearances; not modal: the terminals stay usable.
class SftpTwoPanels : public QDialog
{
    LocalPane *local = new LocalPane;
    SftpPanel *remote;
    Texts texts;

public:
    // folder: the remote folder shown first (the home when empty). A window of its own even with a parent, which
    // it then stays in front of and closes with.
    SftpTwoPanels(const QJsonObject &profile, const QString &platform, const QString &folder, QWidget *parent = nullptr)
        : QDialog(parent, Qt::Window), remote(new SftpPanel(profile, platform))
    {
        setAttribute(Qt::WA_DeleteOnClose);
        resize(1000, 620);
        restoreGeometry(QSettings().value("sftp/twoPanels").toByteArray());
        auto titled = [this](const char *title, QWidget *pane)
        {
            auto *box = new QWidget;
            auto *column = new QVBoxLayout(box);
            column->setContentsMargins(0, 0, 0, 0);
            column->setSpacing(0);
            auto *label = texts.text(new QLabel, title);
            label->setObjectName("empty");
            label->setContentsMargins(8, 4, 8, 2);
            column->addWidget(label);
            column->addWidget(pane, 1);
            return box;
        };
        auto *sides = new QSplitter(Qt::Horizontal);
        sides->setChildrenCollapsible(false);
        sides->addWidget(titled(N("Local"), local));
        sides->addWidget(titled(N("Remote"), remote));
        sides->setStretchFactor(0, 1);
        sides->setStretchFactor(1, 1);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(sides, 1);
        layout->addWidget(remote->queue()); // out of the remote panel: as wide as the tab
        // What belongs to a terminal's sidebar panel.
        remote->monitoring->hide();
        remote->followBox()->hide();
        remote->twoPanels->setVisible(false);
        remote->downloadFolder = [this] { return local->folder(); };
        local->upload = [this](const QStringList &files) { remote->uploadAsking(files); };
        local->dragSource = remote->view();
        local->download = [this] { remote->download(); };
        local->view()->setFocus();
        // No default button: Enter in a path field must not press "Cancel" of the queue.
        for (auto *button : findChildren<QPushButton *>())
            button->setAutoDefault(false);
        // At once and with its dialogs: the user asked for this window.
        remote->run(folder.isEmpty() ? QString(".") : folder);
    }
    LocalPane *computer() const { return local; }
    SftpPanel *server() const { return remote; }
    void retranslate()
    {
        texts.apply();
        local->retranslate();
        remote->retranslate();
    }

    void reject() override { close(); } // Esc: closed as by its button, with the same questions

protected:
    void closeEvent(QCloseEvent *event) override
    {
        // A drag to the desktop is downloading in a nested event loop that still uses the panel: stopped, and the
        // window closes once it has unwound.
        if (remote->dragActive())
        {
            remote->onDragEnded = [this] { close(); };
            remote->cancelDrag();
            return event->ignore();
        }
        // A transfer killed half-way leaves a truncated file; edits not uploaded yet would be lost.
        if ((!remote->transfersIdle() || remote->unsavedEdits() > 0) &&
            QMessageBox::question(this, "CrossTerm",
                                  L("File transfers or remote edits not uploaded yet are still in progress. Close anyway?"),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return event->ignore();
        QSettings().setValue("sftp/twoPanels", saveGeometry());
        event->accept();
    }
};
