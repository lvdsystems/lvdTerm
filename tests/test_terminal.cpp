// TerminalView without a screen: find (count, options, highlight), the
// title and bell a remote program sets off, zoom, scrollback, disconnect
// and reconnect, links, and what counts as the user's input.
// Usage: test_terminal <workdir>   (settings and pictures go there)
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QPaintEvent>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>

#include <cstdio>

#include "ScreenWindow.h"
#include "TerminalDisplay.h"
#include "core/AppSettings.h"
#include "terminal/TerminalView.h"
#include "transports/loopback/LoopbackTransport.h"

static int failures = 0;
#define CHECK(cond)                                                                                                                         \
    do {                                                                                                                                    \
        if (!(cond)) {                                                                                                                      \
            ++failures;                                                                                                                     \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                             \
        }                                                                                                                                   \
    } while (0)

static void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static void pressReturn(QWidget *w, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, mods);
    QCoreApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, mods);
    QCoreApplication::sendEvent(w, &release);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    std::printf("start\n");
    const QString work = QString::fromLocal8Bit(argv[1]);
    QDir().mkpath(work);
    QStandardPaths::setTestModeEnabled(true);
    QDir(work + QStringLiteral("/settings")).removeRecursively();
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work + QStringLiteral("/settings"));

    AppSettings &settings = AppSettings::instance();
    const int globalSize = settings.terminalFont().pointSize();

    ConnectionProfile snapshot;
    snapshot.type = ConnectionProfile::Type::Local;
    snapshot.name = QStringLiteral("probe");
    snapshot.colorScheme = QStringLiteral("Light");
    snapshot.fontSize = 13;
    auto factory = [] { return static_cast<Transport *>(new LoopbackTransport()); };

    TerminalView view(factory(), factory, std::nullopt, snapshot);
    view.setAttribute(Qt::WA_DontShowOnScreen);
    view.resize(760, 420);
    view.show();
    std::printf("shown\n");
    view.connectToHost();
    std::printf("connected\n");
    CHECK(view.transportState() == Transport::State::Connected);

    int titles = 0, bells = 0;
    QString lastTitle;
    QObject::connect(&view, &TerminalView::remoteTitleChanged, [&](const QString &t) {
        ++titles;
        lastTitle = t;
    });
    QObject::connect(&view, &TerminalView::bellRang, [&] { ++bells; });

    auto *display = view.findChild<Konsole::TerminalDisplay *>();
    CHECK(display);
    std::printf("own font: %d pt (global %d), %dx%d cells\n", display->getVTFont().pointSize(), globalSize, display->columns(), display->lines());
    CHECK(display->getVTFont().pointSize() == 13);

    // ---- output: 400 lines, "error" in every 10th, "Error" in every 50th
    QByteArray data;
    for (int i = 0; i < 400; ++i) {
        data += "line " + QByteArray::number(i);
        if (i % 50 == 0)
            data += " Error here";
        else if (i % 10 == 0)
            data += " error here";
        data += "\r\n";
    }
    view.sendBytes(data);
    view.sendBytes("\a"); // within the grace after connecting: not counted
    wait(50);
    CHECK(bells == 0);

    // ---- find
    std::printf("find\n");
    view.showFindBar();
    auto *edit = view.findChild<QLineEdit *>();
    CHECK(edit);
    QLabel *status = nullptr;
    for (QLabel *label : edit->parentWidget()->findChildren<QLabel *>())
        status = label;
    QToolButton *caseButton = nullptr, *regexButton = nullptr;
    for (QToolButton *b : edit->parentWidget()->findChildren<QToolButton *>()) {
        if (b->text() == QStringLiteral("Aa"))
            caseButton = b;
        if (b->text() == QStringLiteral(".*"))
            regexButton = b;
    }
    CHECK(status && caseButton && regexButton);

    edit->setText(QStringLiteral("error"));
    wait(400);
    std::printf("status: '%s'\n", qPrintable(status->text()));
    CHECK(status->text() == QStringLiteral("40 matches"));
    pressReturn(edit); // backwards from the end: the last one
    std::printf("status: '%s'\n", qPrintable(status->text()));
    CHECK(status->text() == QStringLiteral("40 of 40"));
    pressReturn(edit);
    CHECK(status->text() == QStringLiteral("39 of 40"));
    pressReturn(edit, Qt::ShiftModifier); // forwards again
    std::printf("status after Shift+Enter: '%s'\n", qPrintable(status->text()));
    view.grab().save(work + QStringLiteral("/find.png"));

    caseButton->setChecked(true);
    wait(400);
    std::printf("status (match case): '%s'\n", qPrintable(status->text()));
    CHECK(status->text() == QStringLiteral("32 matches"));
    caseButton->setChecked(false);

    edit->setText(QStringLiteral("line 39\\d "));
    wait(400);
    CHECK(status->text() == QStringLiteral("No matches")); // not a regex: taken literally
    regexButton->setChecked(true);
    wait(400);
    std::printf("status (regex): '%s'\n", qPrintable(status->text()));
    CHECK(status->text() == QStringLiteral("1 match")); // "line 390 error here"
    edit->setText(QStringLiteral("line (39"));
    wait(50);
    CHECK(status->text() == QStringLiteral("Invalid pattern"));
    regexButton->setChecked(false);
    edit->setText(QStringLiteral("line 399"));
    wait(400);
    view.grab().save(work + QStringLiteral("/find_highlight.png"));

    // ---- title and bell
    wait(600);
    view.sendBytes("\033]0;user@host: ~/src\a");
    view.sendBytes("\a");
    view.sendBytes("\a"); // too soon after the first
    wait(50);
    CHECK(titles == 1 && lastTitle == QStringLiteral("user@host: ~/src"));
    std::printf("titles %d ('%s'), bells %d\n", titles, qPrintable(lastTitle), bells);
    CHECK(bells == 1);

    // ---- zoom: this pane has its own size, the global one stays
    view.zoom(1);
    CHECK(display->getVTFont().pointSize() == 14);
    CHECK(settings.terminalFont().pointSize() == globalSize);
    view.zoom(0);
    CHECK(display->getVTFont().pointSize() == 13);

    // ---- scrollback
    settings.setScrollbackLines(150);
    edit->setText(QStringLiteral("error"));
    wait(400);
    std::printf("status with 150 lines of scrollback: '%s'\n", qPrintable(status->text()));
    CHECK(status->text() != QStringLiteral("40 matches") && status->text().endsWith(QStringLiteral("matches")));
    settings.setScrollbackLines(5000);
    view.sendBytes("more error\r\n");
    wait(400);
    std::printf("status after growing again: '%s'\n", qPrintable(status->text()));

    // ---- disconnect / reconnect
    CHECK(view.canDisconnect());
    view.disconnectFromHost();
    wait(50);
    CHECK(view.transportState() == Transport::State::Disconnected);
    QPushButton *reconnectButton = nullptr;
    for (QPushButton *b : view.findChildren<QPushButton *>()) {
        if (b->text() == QStringLiteral("Reconnect Now") && b->isVisible())
            reconnectButton = b;
    }
    CHECK(reconnectButton);
    wait(1500); // no automatic reconnect follows
    CHECK(view.transportState() == Transport::State::Disconnected);
    view.reconnect();
    CHECK(view.transportState() == Transport::State::Connected);
    view.grab().save(work + QStringLiteral("/after.png"));

    // ---- the buttons at the right of the title strip
    {
        QHash<QString, QToolButton *> buttons;
        for (QToolButton *b : view.findChildren<QToolButton *>()) {
            if (!b->toolTip().isEmpty() && b->text().isEmpty())
                buttons.insert(b->toolTip(), b);
        }
        QToolButton *clearScreen = buttons.value(QStringLiteral("Clear Screen"));
        QToolButton *clearBuffer = buttons.value(QStringLiteral("Clear Buffer (the screen and the scrollback)"));
        QToolButton *splitH = buttons.value(QStringLiteral("Split Horizontally"));
        QToolButton *splitV = buttons.value(QStringLiteral("Split Vertically"));
        QToolButton *close = buttons.value(QStringLiteral("Close Pane"));
        CHECK(clearScreen && clearBuffer && splitH && splitV && close);
        if (clearScreen && clearBuffer && splitH && splitV && close) {
            CHECK(close->isVisible());
            CHECK(close->geometry().right() > splitV->geometry().right() && splitV->geometry().left() > splitH->geometry().left());
            QList<Qt::Orientation> splits;
            int closes = 0;
            QObject::connect(&view, &TerminalView::splitRequested, [&](Qt::Orientation o) { splits << o; });
            QObject::connect(&view, &TerminalView::closeRequested, [&] { ++closes; });
            splitH->click();
            splitV->click();
            close->click();
            CHECK(splits == QList<Qt::Orientation>({Qt::Horizontal, Qt::Vertical}) && closes == 1);

            view.sendBytes("needle one\r\nneedle two\r\n");
            edit->setText(QStringLiteral("needle"));
            wait(400);
            CHECK(status->text() == QStringLiteral("2 matches"));
            view.grab().save(work + QStringLiteral("/buttons.png"));
            clearBuffer->click();
            wait(400);
            std::printf("status after Clear Buffer: '%s'\n", qPrintable(status->text()));
            CHECK(status->text() == QStringLiteral("No matches"));
            clearScreen->click(); // nothing to check but that it is harmless

        }
    }

    // ---- links and user input, on a fresh pane
    {
        TerminalView second(factory(), factory, std::nullopt, std::nullopt);
        second.setAttribute(Qt::WA_DontShowOnScreen);
        second.resize(760, 420);
        second.show();
        second.connectToHost();
        auto *d = second.findChild<Konsole::TerminalDisplay *>();
        int inputs = 0;
        QByteArray typed;
        QObject::connect(&second, &TerminalView::userInput, [&](const QByteArray &bytes) {
            ++inputs;
            typed += bytes;
        });

        second.sendBytes("see https://example.org/a?b=1 or write to me@example.org now\r\n");
        wait(700);
        const int fw = d->fontWidth(), fh = d->fontHeight();
        auto at = [&](int column) { return d->mapToGlobal(QPoint(column * fw + fw / 2 + 2, fh / 2 + 2)); };
        std::printf("link at col 6: '%s', at col 45: '%s', at col 1: '%s'\n", qPrintable(second.linkAt(at(6))), qPrintable(second.linkAt(at(45))),
                    qPrintable(second.linkAt(at(1))));
        CHECK(second.linkAt(at(6)) == QStringLiteral("https://example.org/a?b=1"));
        CHECK(second.linkAt(at(45)) == QStringLiteral("me@example.org"));
        CHECK(second.linkAt(at(1)).isEmpty());

        // A device-attributes query from the "remote" side: the emulation
        // answers, and that answer is not the user's input.
        second.sendBytes("\033[c");
        wait(50);
        CHECK(inputs == 0);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
        QCoreApplication::sendEvent(d, &press);
        wait(50);
        std::printf("user input events %d: '%s'\n", inputs, typed.constData());
        CHECK(inputs == 1 && typed == "a");

        // Too narrow for the title strip's buttons: they go, and the pane
        // can get that narrow.
        QToolButton *close = nullptr;
        for (QToolButton *b : second.findChildren<QToolButton *>()) {
            if (b->toolTip() == QStringLiteral("Close Pane"))
                close = b;
        }
        CHECK(close && close->isVisible());
        second.resize(200, 420);
        wait(50);
        CHECK(close && !close->isVisible());
        second.resize(200, 420); // and without them it gets narrower still
        wait(50);
        CHECK(second.width() < 260);
        second.resize(760, 420);
        wait(50);
        CHECK(close && close->isVisible());
    }

    // ---- scrolled back: lines look as they did when they were on the screen
    {
        TerminalView pane(factory(), factory, std::nullopt, std::nullopt);
        pane.setAttribute(Qt::WA_DontShowOnScreen);
        pane.resize(760, 420);
        pane.show();
        pane.connectToHost();
        auto *d = pane.findChild<Konsole::TerminalDisplay *>();
        const int rows = d->lines();

        // Every line the same, so a row must not change when the view moves
        // from the live screen into the scrollback. One ends in a narrow
        // character, one in a wide one.
        for (const QByteArray &text : {QByteArray("UDP (17), length 540)"), QByteArray("wide \xe4\xb8\xad")}) {
            QByteArray block;
            for (int i = 0; i < rows * 4; ++i)
                block += text + "\r\n";
            pane.sendBytes(block);
            wait(300);
            auto rowsImage = [&] {
                const QImage all = d->grab().toImage();
                return all.copy(0, 0, d->columns() * d->fontWidth() - 20, (rows - 3) * d->fontHeight());
            };
            const QImage live = rowsImage();
            d->screenWindow()->scrollTo(d->screenWindow()->currentLine() - rows - 2);
            d->updateImage();
            wait(100);
            const QImage scrolled = rowsImage();
            live.save(work + QStringLiteral("/row_live.png"));
            scrolled.save(work + QStringLiteral("/row_scrolled.png"));
            CHECK(live == scrolled);
            d->screenWindow()->scrollTo(d->screenWindow()->lineCount());
            d->screenWindow()->setTrackOutput(true);
            d->updateImage();
        }

        // Going from lines with text to empty ones must repaint them all.
        struct PaintSpy : QObject
        {
            QRegion painted;
            bool eventFilter(QObject *, QEvent *event) override
            {
                if (event->type() == QEvent::Paint)
                    painted |= static_cast<QPaintEvent *>(event)->region();
                return false;
            }
        } spy;
        pane.clearBuffer();
        pane.sendBytes(QByteArray("\r\n").repeated(rows * 2));
        QByteArray text;
        for (int i = 0; i < rows * 2; ++i)
            text += "some text\r\n";
        pane.sendBytes(text);
        wait(300);
        d->installEventFilter(&spy);
        d->screenWindow()->scrollTo(0); // all empty lines
        d->updateImage();
        wait(100);
        d->removeEventFilter(&spy);
        int stale = 0;
        for (int row = 0; row < rows - 2; ++row) {
            if (!spy.painted.contains(QPoint(d->fontWidth() * 3, row * d->fontHeight() + d->fontHeight() / 2 + 2)))
                ++stale;
        }
        std::printf("rows left unpainted after scrolling to empty lines: %d of %d\n", stale, rows - 2);
        CHECK(stale == 0);
    }

    std::printf(failures ? "FAILED: %d\n" : "ALL OK\n", failures);
    return failures ? 1 : 0;
}
