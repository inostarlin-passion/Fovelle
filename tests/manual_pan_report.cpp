#include "manual_pan_report.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTextStream>
#include <algorithm>
#include <cmath>

namespace {
bool saveFile(const QDir &folder, const QString &name, const QByteArray &data)
{
    QSaveFile file(folder.filePath(name));
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

struct Phase
{
    int events = 0, writes = 0, late = 0, candidates = 0;
    std::vector<double> arrivals, switches;

    QString intervals(std::vector<double> &values)
    {
        if (values.empty())
            return QStringLiteral("无可比较间隔");
        std::sort(values.begin(), values.end());
        const auto n = values.size();
        const double median = (values[(n - 1) / 2] + values[n / 2]) / 2;
        return QStringLiteral("中位数 %1 ms，P95 %2 ms")
                .arg(median * 1000, 0, 'f', 2)
                .arg(values[std::ceil(.95 * n) - 1] * 1000, 0, 'f', 2);
    }

    void describe(QTextStream &out)
    {
        out << "非零输入 " << events << " 次，写入 " << writes << " 次，目标到期后返回 " << late
            << " 次\n有效输入间隔  " << intervals(arrivals) << "\n计划切换间隔  "
            << intervals(switches) << "\n计划比输入多至少半个刷新周期的候选  " << candidates
            << " 次\n";
    }
};
} // namespace

bool PanRecording::save(const QDir &directory) const
{
    using Status = PerformanceDisplayProbe::Status;
    auto meta = metadata;
    meta["start_ca_s"] = start;
    QByteArray timeline;
    QString traceText, screenText, summary;
    QTextStream trace(&traceText), screen(&screenText), out(&summary);
    trace.setRealNumberPrecision(17);
    screen.setRealNumberPrecision(17);
    Phase finger, inertia;
    QJsonArray marks;
    int zoomChanges = 0, handoffs = 0, unmatched = 0, ticks = 0;
    int seq = 0;
    QHash<double, int> inputIds;
    const PanRecord *last = nullptr;
    for (const auto &r : records) {
        const QLatin1String kind(r.kind);
        const double ms = (r.time - start) * 1000;
        QJsonObject j{ { "seq", ++seq }, { "kind", kind }, { "ca_s", r.time }, { "ms", ms } };
        auto &phase = r.momentum ? inertia : finger;
        if (kind == "tick" || kind == "write" || kind == "attempt" || kind == "recovery") {
            j["target_s"] = r.target;
            j["period_s"] = r.period;
        }
        if (kind == "tick")
            ++ticks;
        else if (kind == "recovery") {
            j["display_s"] = r.stamp;
            j["accepted"] = r.accepted;
        } else if (kind == "paint") {
            j["bounds"] =
                    QJsonArray{ r.bounds.x(), r.bounds.y(), r.bounds.width(), r.bounds.height() };
            j["movie_frame"] = r.movieFrame;
        } else if (kind == "attempt") {
            j["pending_seq"] = inputIds.value(r.arrival);
            j["on_tick"] = r.onTick;
            j["accepted"] = r.accepted;
            j["margin_ms"] = (r.target - r.time) * 1000;
        } else if (kind == "gesture") {
            j["qt_type"] = r.phase;
            j["value"] = r.magnification;
            j["zoom_before"] = r.zoom;
            j["dx"] = r.delta.x();
            j["dy"] = r.delta.y();
        } else {
            j["zoom"] = r.zoom;
            j["bounds"] =
                    QJsonArray{ r.bounds.x(), r.bounds.y(), r.bounds.width(), r.bounds.height() };
            j["requests"] = qint64(r.requests);
            if (kind != "input")
                j["geometry_writes"] = qint64(r.geometry);
        }
        if (kind == "input") {
            inputIds.insert(r.time, seq);
            if (!r.delta.isNull())
                ++phase.events;
            // Keep event.timestamp separate from the Core Animation time base.
            j["event_s"] = r.stamp;
            j["handled_s"] = r.finished;
            j["phase"] = r.phase;
            j["momentum"] = r.momentum;
            j["shift"] = r.shift;
            j["dx"] = r.delta.x();
            j["dy"] = r.delta.y();
            if (r.phase == 1 || r.phase == 32)
                last = nullptr;
            trace << "FOVELLE_NSEVENT time=" << r.stamp << " dispatch=" << r.time
                  << " delta=QPointF(" << r.delta.x() << ", " << r.delta.y()
                  << ") phase=" << r.phase << " momentum=" << r.momentum << " observe=false\n";
        } else if (kind == "write") {
            // The clock keeps the last effective input. An edge-clamped sample
            // or an empty finger lift can arrive between that input and this write.
            const int input = inputIds.value(r.arrival);
            j["input_seq"] = input;
            j["arrival_s"] = r.arrival;
            j["momentum"] = r.momentum;
            j["after_batch"] = r.afterBatch;
            j["switch_s"] = r.boundary;
            j["margin_ms"] = (r.target - r.time) * 1000;
            trace << "FOVELLE_PAN_FRAME arrival=" << r.arrival << " momentum=" << r.momentum
                  << " batchEnded=" << r.afterBatch << " target=" << r.target
                  << " period=" << r.period << " switchTime=" << r.boundary
                  << " deferred=" << (r.boundary > r.target + r.period) << " write=" << r.time
                  << '\n';
            ++phase.writes;
            unmatched += !input;
            const bool planned = r.period > 0 && r.target > 0 && r.boundary > 0;
            phase.late += planned && r.time >= r.target;
            if (last && planned && input && r.arrival > last->arrival
                && r.arrival - last->arrival <= .100 && r.boundary > last->boundary
                && std::abs(r.period - last->period) <= r.period / 32) {
                const double da = r.arrival - last->arrival;
                const double ds = r.boundary - last->boundary;
                j["arrival_gap_ms"] = da * 1000;
                j["switch_gap_ms"] = ds * 1000;
                if (bool(last->momentum) == bool(r.momentum)) {
                    phase.arrivals.push_back(da);
                    phase.switches.push_back(ds);
                    if (ds - da >= .5 * r.period) {
                        j["long_plan_candidate"] = true;
                        ++phase.candidates;
                    }
                } else if (r.momentum) {
                    ++handoffs;
                    j["handoff"] = true;
                }
            }
            last = planned && input ? &r : nullptr;
        } else if (r.viewport.isValid()) {
            j["viewport"] = QJsonArray{ r.viewport.width(), r.viewport.height() };
            j["clock_running"] = r.running;
            j["pending"] = r.pending;
            if (kind == "mark")
                marks.append(ms);
            else {
                last = nullptr;
                zoomChanges += kind == "zoom";
            }
        }
        timeline += QJsonDocument(j).toJson(QJsonDocument::Compact);
        timeline += '\n';
    }
    screen << "ca_s,ms,status,hash\n";
    int changes = 0;
    for (const auto &sample : frames) {
        const auto status = sample.status;
        changes += status == Status::Changed;
        screen << sample.time << ',' << (sample.time - start) * 1000 << ','
               << (status == Status::Changed            ? "changed"
                           : status == Status::Repeated ? "repeated"
                           : status == Status::Idle     ? "idle"
                                                        : "other")
               << ',' << QString::number(sample.hash, 16) << '\n';
    }
    meta["finger_events"] = finger.events;
    meta["momentum_events"] = inertia.events;
    meta["finger_writes"] = finger.writes;
    meta["momentum_writes"] = inertia.writes;
    meta["unmatched_writes"] = unmatched;
    meta["handoffs"] = handoffs;
    meta["ticks"] = ticks;
    meta["zoom_changes"] = zoomChanges;
    meta["markers_ms"] = marks;
    meta["window_samples"] = int(frames.size());
    meta["window_changes"] = changes;
    meta["window_sampling"] = !meta["window_sampling_requested"].toBool() ? "disabled"
            : frames.isEmpty()                                            ? "unavailable"
                                                                          : "recorded";
    out << (meta.value("replay").toBool()        ? "Fovelle 真人轨迹回放"
                    : meta["synthetic"].toBool() ? "Fovelle 合成自检"
                                                 : "Fovelle 真人平移测试")
        << "    " << meta["started"].toString() << "\n"
        << meta["image"].toString() << "    " << meta["width"].toInt() << " × "
        << meta["height"].toInt() << "    " << meta["backend"].toString() << "    屏幕最高 "
        << meta["max_hz"].toInt() << " Hz\n"
        << "运行 " << meta["duration_ms"].toDouble() / 1000 << " 秒    结束原因 "
        << meta["reason"].toString() << "\n\n手指平移\n";
    finger.describe(out);
    out << "\n松手惯性\n";
    inertia.describe(out);
    out << "\n手指到惯性交接 " << handoffs << " 次，缩放变化 " << zoomChanges << " 次，未匹配写入 "
        << unmatched << " 次\n"
        << (meta.value("display_sample").toBool() ? "屏幕区域采样 " : "窗口采样 ") << frames.size()
        << " 次，中央区域变化 " << changes << " 次\n";
    if (frames.isEmpty())
        out << "本轮未取得画面采样，输入与调度记录仍可使用。\n";
    if (!meta["loaded"].toBool())
        out << "图片未完成加载。\n";
    if (inertia.arrivals.empty())
        out << "没有可比较的惯性间隔。平移时快速松手，并留出减速空间。\n";
    out << "手动标记 " << marks.size() << " 个";
    for (const auto t : marks)
        out << "    " << QString::number(t.toDouble() / 1000, 'f', 3) << " s";
    out << "\n\nswitch_s 记录本次写入可用的切换点。惯性位移可分多次显示，计划间隔不能代表画面间隔。"
           "候选按同阶段相邻有效输入与计划间隔之差筛查。窗口变化可能受缩放、"
           "遮挡或采样影响，不能由此计算物理屏幕掉帧率。\n";
    // Attempt every file even if one write fails. No stdout logs in the hot path.
    bool ok = saveFile(directory, "timeline.jsonl", timeline);
    ok &= saveFile(directory, "frames.csv", screenText.toUtf8());
    ok &= saveFile(directory, "pan.log", traceText.toUtf8());
    ok &= saveFile(directory, "session.json", QJsonDocument(meta).toJson());
    ok &= saveFile(directory, "summary.txt", summary.toUtf8());
    return ok;
}
