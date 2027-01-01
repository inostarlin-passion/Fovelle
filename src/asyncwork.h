#ifndef ASYNCWORK_H
#define ASYNCWORK_H

#include <QObject>
#include <QScopeGuard>
#include <atomic>
#include <functional>
#include <memory>

namespace QvAsync {
enum class Lane {
    Shared,
    Foreground,
    Vector,
    Comparison,
    ThumbnailDecode,
    ThumbnailActivation,
    FileMetadata,
    FrameExport,
    Histogram,
    ConversionPreview,
    ConversionEstimate,
    ConversionThumbnail
};

struct State
{
    std::atomic<bool> canceled{ false };
};
using Ticket = std::shared_ptr<State>;
using Delivery = std::function<void()>;

class Executor
{
public:
    virtual ~Executor() = default;
    virtual bool submit(std::function<void()> work, int priority, Lane lane) = 0;
};

class CompletionRelay final : public QObject
{
    Q_OBJECT

signals:
    void ready(QvAsync::Delivery delivery);
};

Executor &defaultExecutor();
std::shared_ptr<CompletionRelay> relayFor(QObject &receiver);
int thumbnailDecodeWorkers();
void cancel(const Ticket &ticket);
Ticket setCurrentTicket(Ticket ticket);
bool schedule(std::function<void()> work, int priority = 0, Lane lane = Lane::Shared);

// Discard queued work and invalidate outstanding delivery before waiting for
// the active lanes against one deadline. A timed-out executor stays closed.
bool drain(int timeoutMs);
inline constexpr int ShutdownGraceMs = 250;
void finishOrExit(int exitCode = 75, int timeoutMs = ShutdownGraceMs);
bool isCanceled();
void registerChild(qint64 pid);
void unregisterChild(qint64 pid);

template <class Work, class Completion>
Ticket run(QObject &receiver, Work work, Completion completion, int priority = 0,
           Lane lane = Lane::Shared, Executor &executor = defaultExecutor())
{
    auto ticket = std::make_shared<State>();
    const auto relay = relayFor(receiver);
    QObject::connect(
            &receiver, &QObject::destroyed, relay.get(), [ticket] { cancel(ticket); },
            Qt::DirectConnection);
    const bool accepted = executor.submit(
            [ticket, relay, work = std::move(work), completion = std::move(completion)]() mutable {
                const auto previous = setCurrentTicket(ticket);
                const auto restoreTicket = qScopeGuard([&] { setCurrentTicket(previous); });
                if (isCanceled())
                    return;
                auto result = work();
                if (isCanceled())
                    return;
                emit relay->ready([ticket, completion = std::move(completion),
                                   result = std::move(result)]() mutable {
                    if (!ticket->canceled.load())
                        completion(std::move(result));
                });
            },
            priority, lane);
    if (!accepted)
        cancel(ticket);
    return ticket;
}
} // namespace QvAsync

Q_DECLARE_METATYPE(QvAsync::Delivery)
#endif
