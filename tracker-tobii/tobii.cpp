/* Copyright (c) 2023, Khoa Nguyen <khoanguyen@3forcom.com>

 * Permission to use, copy, modify, and/or distribute this
 * software for any purpose with or without fee is hereby granted,
 * provided that the above copyright notice and this permission
 * notice appear in all copies.
 */

#include "tobii.h"
#include "compat/math-imports.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QLibrary>
#include <QMessageBox>
#include <QMutexLocker>
#include <QProcess>
#include <type_traits>

static constexpr double rad_to_deg = 180.0 * M_1_PI;
static constexpr double mm_to_cm = 0.1;

static void url_receiver(char const* url, void* user_data)
{
    char* buffer = (char*)user_data;
    if (*buffer != '\0')
        return; // only keep first value

    if (strlen(url) < 256)
        strcpy(buffer, url);
}

static void head_pose_callback(tobii_head_pose_t const* head_pose, void* user_data)
{
    // Store the latest head pose data in the supplied storage
    tobii_head_pose_t* head_pose_storage = (tobii_head_pose_t*)user_data;
    *head_pose_storage = *head_pose;
}

struct tobii_tracker::session
{
    // Game Hub ships Stream Engine 7. Its head pose layout matches the
    // bundled 2.x SDK, but device creation takes an extra field-of-use argument.
    using create_v7_fn = tobii_error_t (TOBII_CALL *)(tobii_api_t*, const char*, int, tobii_device_t**);
    create_v7_fn create_v7 = nullptr;
    QLibrary library;
    decltype(&tobii_api_create) create_api = tobii_api_create;
    decltype(&tobii_api_destroy) destroy_api = tobii_api_destroy;
    decltype(&tobii_enumerate_local_device_urls) enumerate = tobii_enumerate_local_device_urls;
    decltype(&tobii_device_destroy) destroy_device = tobii_device_destroy;
    decltype(&tobii_head_pose_subscribe) subscribe = tobii_head_pose_subscribe;
    decltype(&tobii_head_pose_unsubscribe) unsubscribe = tobii_head_pose_unsubscribe;
    decltype(&tobii_device_process_callbacks) process = tobii_device_process_callbacks;
    decltype(&tobii_error_message) message = tobii_error_message;

    tobii_api_t* api = nullptr;
    tobii_device_t* device = nullptr;
    bool subscribed = false;
    bool allow_tracker6_fallback = false;

    ~session()
    {
        if (subscribed)
            unsubscribe(device);
        if (device)
            destroy_device(device);
        if (api)
            destroy_api(api);
    }

    static QString ensure_game_hub()
    {
        auto* worker = QThread::currentThread();
        if (worker->isInterruptionRequested())
            return {};

        QProcess helper;
        helper.start(QCoreApplication::applicationDirPath() + "/opentrack-tobii-session.exe",
                     {"--ensure-running"});
        QElapsedTimer timer;
        timer.start();
        while (helper.state() != QProcess::NotRunning && !helper.waitForFinished(50))
        {
            if (!worker->isInterruptionRequested() && timer.elapsed() < 10000)
                continue;
            // Only the startup helper is ours. Game Hub runs detached.
            helper.kill();
            helper.waitForFinished();
            return "Timed out starting Game Hub.";
        }
        if (helper.error() == QProcess::FailedToStart)
            return "Could not start the opentrack Game Hub helper: " + helper.errorString();
        if (helper.exitStatus() == QProcess::NormalExit && helper.exitCode() == 0)
            return {};
        const auto reply = QString::fromUtf8(helper.readAllStandardOutput()).trimmed();
        return reply.isEmpty() ? QString("Could not start Game Hub.") : reply;
    }

    bool load_game_hub()
    {
        const QString root = qEnvironmentVariable("LOCALAPPDATA");
        if (root.isEmpty() || !QDir::isAbsolutePath(root))
            return false;
        library.setFileName(QDir(root).filePath("TobiiGameHub/current/tobii_stream_engine.dll"));
        const auto version = reinterpret_cast<decltype(&tobii_get_api_version)>(library.resolve("tobii_get_api_version"));
        tobii_version_t v{};
        if (!version || version(&v) != TOBII_ERROR_NO_ERROR || v.major != 7)
            return false;

        const auto load = [this](auto& fn, const char* name) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(library.resolve(name));
            return fn != nullptr;
        };
        return load(create_v7, "tobii_device_create") &&
               load(create_api, "tobii_api_create") &&
               load(destroy_api, "tobii_api_destroy") &&
               load(enumerate, "tobii_enumerate_local_device_urls") &&
               load(destroy_device, "tobii_device_destroy") &&
               load(subscribe, "tobii_head_pose_subscribe") &&
               load(unsubscribe, "tobii_head_pose_unsubscribe") &&
               load(process, "tobii_device_process_callbacks") &&
               load(message, "tobii_error_message");
    }

    QString start(tobii_head_pose_t& pose)
    {
        auto result = create_api(&api, nullptr, nullptr);
        if (result != TOBII_ERROR_NO_ERROR)
            return QString("Tobii initialization failed: %1").arg(message(result));

        char url[256] = {};
        result = enumerate(api, url_receiver, url);
        if (result != TOBII_ERROR_NO_ERROR)
            return QString("Tobii discovery failed: %1").arg(message(result));
        // A detected legacy tracker stays on the bundled SDK, even when
        // connecting or subscribing fails. Never switch it to Game Hub.
        const bool ht1 = QByteArray(url).startsWith("tobii-prp://HT1-");
        allow_tracker6_fallback = !create_v7 && (!url[0] || ht1);
        if (!url[0] && !create_v7)
            return "No Tobii device found. For Tracker 6, install and configure Tobii Game Hub.";
        if (create_v7 && url[0] && !ht1)
            return "Game Hub connected to a different tracker. Check the Tracker 6 connection.";

        if (create_v7 && !url[0])
        {
            if (auto error = ensure_game_hub(); !error.isEmpty())
                return error;
        }

        // Game Hub publishes the Tracker 6 endpoint asynchronously on startup.
        constexpr int store_or_transfer_false = 1;
        QElapsedTimer timer;
        timer.start();
        for (;;)
        {
            if (create_v7 && QThread::currentThread()->isInterruptionRequested())
                return {};
            if (!url[0])
            {
                result = enumerate(api, url_receiver, url);
                if (result != TOBII_ERROR_NO_ERROR)
                    return QString("Tobii discovery failed: %1").arg(message(result));
                if (!url[0])
                {
                    if (timer.elapsed() >= 20000)
                        return "Game Hub started but Tracker 6 did not become ready.";
                    QThread::msleep(200);
                    continue;
                }
                if (!QByteArray(url).startsWith("tobii-prp://HT1-"))
                    return "Game Hub connected to a different tracker. Check the Tracker 6 connection.";
            }
            tobii_device_t* connected = nullptr;
            result = create_v7 ? create_v7(api, url, store_or_transfer_false, &connected)
                               : tobii_device_create(api, url, &connected);
            if (result == TOBII_ERROR_NO_ERROR)
            {
                device = connected;
                break;
            }
            const bool transient = result == TOBII_ERROR_CONNECTION_FAILED ||
                                   result == TOBII_ERROR_TIMED_OUT || result == TOBII_ERROR_NOT_AVAILABLE;
            if (!create_v7 || !transient || timer.elapsed() >= 20000)
                break;
            QThread::msleep(200);
        }
        if (result != TOBII_ERROR_NO_ERROR)
            return QString("Tobii connection failed: %1").arg(message(result));

        result = subscribe(device, head_pose_callback, &pose);
        if (result != TOBII_ERROR_NO_ERROR)
            return QString("Tobii head pose subscription failed: %1").arg(message(result));
        subscribed = true;
        return {};
    }
};

tobii_tracker::tobii_tracker() = default;

tobii_tracker::~tobii_tracker()
{
    requestInterruption();
    wait();
    QMutexLocker lck(&mtx);
    active.reset();
}

module_status tobii_tracker::start_tracker(QFrame*)
{
    QMutexLocker lck(&mtx);
    if (active || pending)
        return status_ok();

    auto candidate = std::make_unique<session>();
    const QString failure = candidate->start(latest_head_pose);
    if (failure.isEmpty())
    {
        active = std::move(candidate);
        return status_ok();
    }
    if (!candidate->allow_tracker6_fallback)
        return error(failure);

    candidate = std::make_unique<session>();
    if (!candidate->load_game_hub())
        return error(failure);
    pending = std::move(candidate);
    start();
    return status_ok();
}

void tobii_tracker::run()
{
    // The pipeline can poll data() while Game Hub starts. Publish only a
    // fully subscribed device, and never hold the pose lock while waiting.
    const QString failure = pending->start(latest_head_pose);
    if (isInterruptionRequested())
        return;
    if (failure.isEmpty())
    {
        QMutexLocker lck(&mtx);
        active = std::move(pending);
        return;
    }

    // The tracker owns the queued notification and the window. Stop drops
    // both, including errors that arrive just as the user changes profiles.
    QMetaObject::invokeMethod(this, [this, failure] {
        pending.reset();
        startup_error = std::make_unique<QMessageBox>(
            QMessageBox::Critical, tr("Tobii Eye Tracker"), failure, QMessageBox::Ok);
        startup_error->setInformativeText(tr("Click Stop, then Start to try again."));
        startup_error->show();
    }, Qt::QueuedConnection);
}

void tobii_tracker::data(double* data)
{
    QMutexLocker lck(&mtx);
    if (!active || active->process(active->device) != TOBII_ERROR_NO_ERROR)
    {
        return;
    }

    // Tobii coordinate system is different from opentrack's
    // Tobii: +x is to the right, +y is up, +z is towards the user
    // Rotation xyz is in radians, x is pitch, y is yaw, z is roll

    if (latest_head_pose.position_validity == TOBII_VALIDITY_VALID)
    {
        data[TX] = -latest_head_pose.position_xyz[0] * mm_to_cm;
        data[TY] = latest_head_pose.position_xyz[1] * mm_to_cm;
        data[TZ] = latest_head_pose.position_xyz[2] * mm_to_cm;
    }

    if (latest_head_pose.rotation_validity_xyz[0] == TOBII_VALIDITY_VALID)
    {
        data[Pitch] = latest_head_pose.rotation_xyz[0] * rad_to_deg;
    }

    if (latest_head_pose.rotation_validity_xyz[1] == TOBII_VALIDITY_VALID)
    {
        data[Yaw] = -latest_head_pose.rotation_xyz[1] * rad_to_deg;
    }

    if (latest_head_pose.rotation_validity_xyz[2] == TOBII_VALIDITY_VALID)
    {
        data[Roll] = latest_head_pose.rotation_xyz[2] * rad_to_deg;
    }
}

OPENTRACK_DECLARE_TRACKER(tobii_tracker, tobii_dialog, tobii_metadata)
