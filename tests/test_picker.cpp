// The split picker, the saved-connections tree it shares with the dock,
// and exporting / importing connections - without a screen.
// Usage: test_picker <workdir>   (settings and exports go there)
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLayout>
#include <QLineEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QTreeWidgetItemIterator>

#include <cstdio>

#include "core/AppSettings.h"
#include "core/ProfileStore.h"
#include "ui/ProfileTreeWidget.h"
#include "ui/SplitPicker.h"

Q_DECLARE_METATYPE(ConnectionProfile)

static int failures = 0;
#define CHECK(cond)                                                                                                                         \
    do {                                                                                                                                    \
        if (!(cond)) {                                                                                                                      \
            ++failures;                                                                                                                     \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                             \
        }                                                                                                                                   \
    } while (0)

static ConnectionProfile ssh(const QString &name, const QString &folder, const QString &host, const QString &user)
{
    ConnectionProfile p;
    p.name = name;
    p.folder = folder;
    p.type = ConnectionProfile::Type::Ssh;
    p.ssh.host = host;
    p.ssh.username = user;
    p.ssh.password = QStringLiteral("s3cret-") + name;
    return p;
}

static QStringList visibleNames(ProfileTreeWidget *tree)
{
    QStringList names;
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if (tree->kindOf(*it) == ProfileTreeWidget::ConnectionKind && !(*it)->isHidden())
            names << (*it)->text(0);
    }
    return names;
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    const QString work = QString::fromLocal8Bit(argv[1]);
    QDir().mkpath(work);
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work + QStringLiteral("/settings"));
    QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/connections.json"));
    QDir(work + QStringLiteral("/settings")).removeRecursively();
    std::printf("data dir: %s\n", qPrintable(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)));

    qRegisterMetaType<ConnectionProfile>();
    ProfileStore store;
    CHECK(store.profiles().isEmpty());
    const ConnectionProfile db = ssh(QStringLiteral("db-01"), QStringLiteral("Prod/Databases"), QStringLiteral("10.0.0.5"), QStringLiteral("postgres"));
    const ConnectionProfile web = ssh(QStringLiteral("web-01"), QStringLiteral("Prod"), QStringLiteral("web.example.org"), QStringLiteral("deploy"));
    const ConnectionProfile testDb = ssh(QStringLiteral("db-test"), QStringLiteral("Test"), QStringLiteral("10.1.0.5"), QStringLiteral("postgres"));
    ConnectionProfile serial;
    serial.name = QStringLiteral("Console");
    serial.type = ConnectionProfile::Type::Serial;
    serial.serial.portName = QStringLiteral("COM7");
    for (const ConnectionProfile &p : {db, web, testDb, serial})
        store.addProfile(p);
    store.addEmptyFolder(QStringLiteral("Empty"));

    // ---- the picker
    SplitPicker picker(&store);
    picker.setAttribute(Qt::WA_DontShowOnScreen);
    picker.resize(420, 360);
    picker.show();
    auto *tree = picker.findChild<ProfileTreeWidget *>();
    auto *search = picker.findChild<QLineEdit *>();
    CHECK(tree && search);
    CHECK(picker.focusProxy() == search);
    CHECK(tree->shownConnections() == 4);
    CHECK(tree->columnCount() == 2);

    QSignalSpy chosen(&picker, &SplitPicker::profileChosen);
    QSignalSpy cancelled(&picker, &SplitPicker::cancelled);

    search->setText(QStringLiteral("prod db"));
    CHECK(visibleNames(tree) == QStringList{QStringLiteral("db-01")});
    CHECK(tree->currentItem() && tree->currentItem()->text(0) == QStringLiteral("db-01"));
    search->setText(QStringLiteral("POSTGRES"));
    CHECK(visibleNames(tree).size() == 2);
    search->setText(QStringLiteral("com7"));
    CHECK(visibleNames(tree) == QStringList{QStringLiteral("Console")});
    search->setText(QStringLiteral("serial"));
    CHECK(visibleNames(tree) == QStringList{QStringLiteral("Console")});
    search->setText(QStringLiteral("nothing-like-this"));
    CHECK(visibleNames(tree).isEmpty());
    QTest::keyClick(search, Qt::Key_Return);
    CHECK(chosen.isEmpty());

    // keyboard, from the search box
    search->setText(QStringLiteral("postgres"));
    const QString first = tree->currentItem()->text(0);
    QTest::keyClick(search, Qt::Key_Down);
    const QString second = tree->currentItem()->text(0);
    CHECK(first != second);
    QTest::keyClick(search, Qt::Key_Down); // stays on the last
    CHECK(tree->currentItem()->text(0) == second);
    QTest::keyClick(search, Qt::Key_Up);
    CHECK(tree->currentItem()->text(0) == first);
    QTest::keyClick(search, Qt::Key_Return);
    CHECK(chosen.size() == 1);
    if (chosen.size() == 1)
        CHECK(chosen.first().first().value<ConnectionProfile>().name == first);
    std::printf("order for 'postgres': %s, %s\n", qPrintable(first), qPrintable(second));

    // typing with the tree focused goes to the box
    search->clear();
    QTest::keyClick(tree, Qt::Key_W);
    CHECK(search->text() == QStringLiteral("w"));
    CHECK(visibleNames(tree) == QStringList{QStringLiteral("web-01")});
    QTest::keyClick(search, Qt::Key_Escape);
    CHECK(cancelled.size() == 1);

    // ---- recent group and remembered folders
    search->clear();
    AppSettings::instance().noteConnectionUsed(web.id.toString());
    AppSettings::instance().noteConnectionUsed(db.id.toString());
    QCoreApplication::processEvents();
    QTreeWidgetItem *top = tree->topLevelItem(0);
    CHECK(top && tree->kindOf(top) == ProfileTreeWidget::RecentGroupKind);
    if (top && top->childCount() == 2) {
        CHECK(top->child(0)->text(0).startsWith(QStringLiteral("db-01")));
        CHECK(top->child(1)->text(0).startsWith(QStringLiteral("web-01")));
    } else {
        CHECK(false);
    }
    CHECK(tree->shownConnections() == 6);
    search->setText(QStringLiteral("db"));
    CHECK(tree->shownConnections() == 2); // the Recent group is hidden while searching
    search->clear();

    QTreeWidgetItem *prod = nullptr;
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if (tree->kindOf(*it) == ProfileTreeWidget::FolderKind && tree->folderPathOf(*it) == QStringLiteral("Prod"))
            prod = *it;
    }
    CHECK(prod && prod->isExpanded());
    if (prod)
        tree->collapseItem(prod);
    CHECK(AppSettings::instance().collapsedConnectionFolders() == QStringList{QStringLiteral("Prod")});
    QCoreApplication::processEvents();
    {
        ProfileTreeWidget other(&store); // another view: the dock
        bool collapsed = false;
        for (QTreeWidgetItemIterator it(&other); *it; ++it) {
            if (other.kindOf(*it) == ProfileTreeWidget::FolderKind && other.folderPathOf(*it) == QStringLiteral("Prod"))
                collapsed = !(*it)->isExpanded();
        }
        CHECK(collapsed);
        // a search opens it without forgetting
        other.setFilter(QStringLiteral("web"));
        CHECK(other.shownConnections() == 1);
        other.setFilter(QString());
        CHECK(AppSettings::instance().collapsedConnectionFolders() == QStringList{QStringLiteral("Prod")});
    }

    // a small pane is still usable
    picker.resize(90, 80);
    QCoreApplication::processEvents();
    CHECK(picker.layout()->minimumSize().width() <= 120);
    std::printf("picker minimumSizeHint %dx%d, minimumSize after layout %dx%d\n", picker.minimumSizeHint().width(), picker.minimumSizeHint().height(),
                picker.layout() ? picker.layout()->minimumSize().width() : -1, picker.layout() ? picker.layout()->minimumSize().height() : -1);
    picker.resize(420, 360);
    picker.grab().save(work + QStringLiteral("/picker.png"));
    search->setText(QStringLiteral("prod"));
    picker.grab().save(work + QStringLiteral("/picker_filtered.png"));
    picker.resize(200, 200);
    picker.grab().save(work + QStringLiteral("/picker_small.png"));

    // ---- export / import
    const QString plainPath = work + QStringLiteral("/export_plain.json");
    const QString safePath = work + QStringLiteral("/export_safe.json");
    CHECK(store.exportToFile(safePath, false));
    CHECK(store.exportToFile(plainPath, true));
    auto read = [](const QString &path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return QByteArray();
        return f.readAll();
    };
    CHECK(!read(safePath).contains("s3cret"));
    CHECK(!read(safePath).contains("Protected"));
    CHECK(read(plainPath).contains("s3cret-db-01"));
    CHECK(!read(plainPath).contains("Protected"));

    int skipped = 0;
    CHECK(store.importFromFile(safePath, &skipped) == 0); // all already here
    CHECK(skipped == 4);
    CHECK(store.profiles().size() == 4);

    store.removeProfile(db.id);
    ConnectionProfile changedWeb = web;
    changedWeb.ssh.host = QStringLiteral("other.example.org");
    store.updateProfile(changedWeb);
    store.removeFolder(QStringLiteral("Empty"));
    CHECK(store.importFromFile(plainPath, &skipped) == 2); // db back, web as a second connection
    CHECK(skipped == 2);
    CHECK(store.profiles().size() == 5);
    bool dbBack = false;
    for (const ConnectionProfile &p : store.profiles()) {
        if (p.id == db.id)
            dbBack = p.ssh.password == QStringLiteral("s3cret-db-01");
    }
    CHECK(dbBack);
    CHECK(store.emptyFolders().contains(QStringLiteral("Empty")));

    store.removeProfile(testDb.id);
    CHECK(store.importFromFile(safePath, &skipped) == 1);
    for (const ConnectionProfile &p : store.profiles()) {
        if (p.id == testDb.id)
            CHECK(p.ssh.password.isEmpty() && p.ssh.host == QStringLiteral("10.1.0.5"));
    }
    QString error;
    CHECK(store.importFromFile(work + QStringLiteral("/picker.png"), &skipped, &error) == -1);
    std::printf("bad file: %s\n", qPrintable(error));

    // a reload from disk sees the same thing
    ProfileStore reloaded;
    CHECK(reloaded.profiles().size() == store.profiles().size());

    QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/connections.json"));
    // Qt's test mode keeps application data in a "qttest" folder of its own;
    // nothing of this test is left there.
    if (const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation); dataDir.contains(QLatin1String("qttest")))
        QDir(dataDir).removeRecursively();
    std::printf(failures ? "FAILED: %d\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
