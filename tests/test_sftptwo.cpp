// Two-panel SFTP window: the local list, and what crosses from one side to the other. No server: the remote list is
// filled by hand and the transfers fail against a closed port.
#include <QtWidgets> // icons.h assumes QMap is already included
#include "sftp-two.h"
#include "appearance.h"
#include <cstdio>

static int failures = 0;
static void check(bool ok, const QByteArray &what)
{
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what.constData());
    failures += !ok;
}

static bool wait(int ms, const std::function<bool()> &done)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms && !done())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return done();
}

static QAction *actionOf(QWidget *view, const char *tip)
{
    for (auto *a : view->actions())
        if (a->toolTip() == tip)
            return a;
    return nullptr;
}

// Selects the row of the local list with this name once the model has listed it.
static bool selectLocal(LocalPane *pane, const QString &name)
{
    auto *view = pane->view();
    return wait(10000, [&]
                {
                    for (int row = 0; row < view->model()->rowCount(view->rootIndex()); ++row)
                    {
                        const auto index = view->model()->index(row, 0, view->rootIndex());
                        if (index.data().toString() != name)
                            continue;
                        view->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                        view->setCurrentIndex(index);
                        return true;
                    }
                    return false;
                });
}

int main(int argc, char **argv)
{
    // ssh may run this executable as SSH_ASKPASS: answer "no password" instead of starting the test again.
    if (isAskpassInvocation(argc))
        return 1;
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("CrossTermTests"); // settings of its own
    if (argc > 2) // the picture in one of the program's appearances: "mac-dark", "mac-light"...
        app.setStyleSheet(appearanceStyleSheet(appearanceFromKey(argv[2], true), {}));
    QTemporaryDir tree;
    QDir(tree.path()).mkpath("sub");
    for (const auto *name : {"a.txt", "sub/b.txt"})
    {
        QFile f(tree.filePath(name));
        f.open(QIODevice::WriteOnly);
        f.write("data");
    }
    const auto root = QDir::cleanPath(tree.path());

    auto *two = new SftpTwoPanels(QJsonObject{{"protocol", "ssh"}, {"host", "127.0.0.1"}, {"port", 1}, {"user", "test"}},
                                  "windows", {});
    auto *local = two->computer();
    auto *remote = two->server();
    two->show();
    check(two->isWindow(), "a window of its own");
    check(remote->queue()->parentWidget() == two, "the transfer queue spans both panels");
    check(!remote->monitoring->isVisibleTo(two) && !remote->followBox()->isVisibleTo(two) && !remote->twoPanels->isVisible(),
          "the sidebar-only controls are hidden");

    // Local navigation.
    check(local->go(root) && local->folder() == root, "local folder shown");
    check(!local->go(root + "/missing") && local->folder() == root, "a folder that does not exist is refused");
    check(selectLocal(local, "sub"), "local folder listed");
    emit local->view()->activated(local->view()->currentIndex());
    check(local->folder() == root + "/sub", "activating a folder enters it");
    local->up();
    check(local->folder() == root, "Parent directory goes up");
    actionOf(local->view(), "Back")->trigger();
    check(local->folder() == root + "/sub", "Back returns to the folder left");
    actionOf(local->view(), "Forward")->trigger();
    check(local->folder() == root, "Forward undoes Back");

    // Remote list filled by hand; the first listing of the unreachable server only fails.
    remote->showListing("Remote working directory: /home/test\nRemote working directory: /srv/www\n"
                        "-rw-r--r--    1 test     test            5 Nov 20 10:00 notes.txt\n",
                        {});
    auto *queue = remote->queue()->findChild<QTreeWidget *>();
    // Download: straight into the folder of the local panel, no folder dialog.
    remote->view()->setCurrentItem(remote->view()->topLevelItem(1));
    remote->download();
    check(remote->transferCount() == 1 &&
              queue->topLevelItem(0)->toolTip(0) == QDir::toNativeSeparators(root + "/notes.txt"),
          "Download goes to the local panel's folder");
    // Upload: the local selection, into the listed remote folder.
    check(selectLocal(local, "a.txt"), "local file listed");
    actionOf(local->view(), "Upload files")->trigger();
    check(remote->transferCount() == 2 && queue->topLevelItem(1)->text(0) == "a.txt" &&
              queue->topLevelItem(1)->toolTip(0) == QDir::toNativeSeparators(root + "/a.txt"),
          "Upload queues the local selection");
    if (argc > 1) // a picture of the window for a visual check
    {
        two->resize(1000, 620);
        wait(500, [] { return false; }); // the queue takes the height of its rows from the event loop
        two->grab().save(argv[1]);
    }
    check(wait(60000, [&] { return remote->transfersIdle(); }), "transfers to a closed port end");
    QPointer<SftpTwoPanels> alive(two);
    check(two->close(), "closes without a question once nothing is in progress");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(!alive, "deleted when closed");
    std::printf("%s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
