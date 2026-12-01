#include "asyncwork.h"

#include <QCoreApplication>
#include <QProcess>
#include <QSemaphore>
#include <deque>
#include <QtTest>

class ManualExecutor final : public QvAsync::Executor
{
public:
    bool submit(std::function<void()> work, int, QvAsync::Lane) override
    {
        queue.push_back(std::move(work));
        return true;
    }

    void runFront()
    {
        auto work = std::move(queue.front());
        queue.pop_front();
        work();
    }

    std::deque<std::function<void()>> queue;
};

class ArchitectureAsync : public QObject
{
    Q_OBJECT

private slots:
    void ownerCancellation()
    {
        ManualExecutor executor;
        auto owner = std::make_unique<QObject>();
        int started = 0;
        int delivered = 0;
        auto work = [&] { return ++started; };
        auto completion = [&](int result) { delivered += result; };
        QvAsync::cancel(QvAsync::run(*owner, work, completion, 0, QvAsync::Lane::Shared, executor));
        executor.runFront();
        QCOMPARE(started, 0);

        const auto queued =
                QvAsync::run(*owner, work, completion, 0, QvAsync::Lane::Shared, executor);
        executor.runFront();
        QvAsync::cancel(queued);
        QCoreApplication::processEvents();
        QCOMPARE(delivered, 0);

        QvAsync::run(*owner, work, completion, 0, QvAsync::Lane::Shared, executor);
        executor.runFront();
        owner.reset();
        QCoreApplication::processEvents();
        QCOMPARE(delivered, 0);

        owner = std::make_unique<QObject>();
        QvAsync::run(*owner, work, completion, 0, QvAsync::Lane::Shared, executor);
        owner.reset();
        executor.runFront();
        QCOMPARE(started, 2);

        QObject liveOwner;
        QvAsync::run(liveOwner, work, completion, 0, QvAsync::Lane::Shared, executor);
        executor.runFront();
        QCOMPARE(delivered, 0);
        QCoreApplication::processEvents();
        QCOMPARE(delivered, 3);
        QCoreApplication::processEvents();
        QCOMPARE(delivered, 3);
    }

    void isolatedLanesAndDeadline()
    {
        auto started = std::make_shared<QSemaphore>();
        auto release = std::make_shared<QSemaphore>();
        for (int i = 0; i != 2; ++i) {
            QvAsync::schedule(
                    [started, release] {
                        started->release();
                        release->tryAcquire(1, 4000);
                    },
                    0, QvAsync::Lane::ThumbnailDecode);
        }
        QVERIFY(started->tryAcquire(2, 2000));
        auto foreground = std::make_shared<QSemaphore>();
        QvAsync::schedule([foreground] { foreground->release(); }, 0, QvAsync::Lane::Foreground);
        QVERIFY(foreground->tryAcquire(1, 1000));

        QObject owner;
        bool lateDelivery = false;
        QvAsync::run(owner, [] { return 1; }, [&](int) { lateDelivery = true; });
        QVERIFY(!QvAsync::drain(25));
        QVERIFY(!QvAsync::schedule([] { }, 0, QvAsync::Lane::Foreground));
        release->release(2);
        QVERIFY(QvAsync::drain(2000));
        QCoreApplication::processEvents();
        QVERIFY(!lateDelivery);
    }
    void processShutdown()
    {
        for (const bool slow : { false, true }) {
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(),
                        { "--shutdown-probe", slow ? "2000" : "0" });
            QVERIFY(child.waitForStarted(2000));
            QVERIFY(child.waitForFinished(1500));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), slow ? 75 : 0);
        }
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 3 && args.at(1) == "--shutdown-probe") {
        auto entered = std::make_shared<QSemaphore>();
        const auto delay = args.at(2).toULong();
        QvAsync::schedule([entered, delay] {
            entered->release();
            QThread::msleep(delay);
        });
        if (!entered->tryAcquire(1, 1000))
            return 1;
        QvAsync::finishOrExit(75, 60);
        return QvAsync::schedule([] { }) ? 2 : 0;
    }
    ArchitectureAsync tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "architecture_async.moc"
