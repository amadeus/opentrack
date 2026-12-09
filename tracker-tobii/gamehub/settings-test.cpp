#include "settings.hpp"
#include <QTemporaryDir>
#include <QCoreApplication>
#include <cstdio>

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "failed at line %d: %s\n", __LINE__, #condition); return 1; } } while (false)

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QDir data(tmp.path());
    CHECK(data.mkdir("Settings"));
    const auto put = [&data](QString name, QByteArray text) {
        QFile f(data.filePath("Settings/" + name));
        return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
    };
    const auto get = [&data](QString name) {
        QFile f(data.filePath("Settings/" + name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
    };
    const QByteArray original = R"({"id":111,"nested":{"isEnabled":true},"isEnabled": true,"label":"é"})";
    const QByteArray already_off = R"({"id":222,"isEnabled":false})";
    CHECK(put("111.settings.json", original));
    CHECK(put("222.settings.json", already_off));
    CHECK(put("devicesettings.json", "untouched"));
    CHECK(put("111.extra.profile.json", "untouched"));
    gamehub_settings settings(data);
    CHECK(settings.set_all(false).isEmpty());
    CHECK(settings.set_all(false).isEmpty());
    CHECK(get("111.settings.json") == QByteArray(original).replace(": true", ": false"));
    CHECK(get("222.settings.json") == already_off);
    CHECK(get("devicesettings.json") == "untouched");
    CHECK(get("111.extra.profile.json") == "untouched");
    CHECK(settings.set_all(true).isEmpty());
    CHECK(settings.set_all(true).isEmpty());
    CHECK(get("111.settings.json") == original);
    CHECK(get("222.settings.json") == QByteArray(already_off).replace("false", "true"));
    CHECK(put("333.settings.json", "broken"));
    CHECK(!settings.set_all(false).isEmpty());
    CHECK(get("111.settings.json") == original);
    CHECK(put("333.settings.json", R"({"id":334,"isEnabled":false})"));
    CHECK(!settings.set_all(false).isEmpty());
    CHECK(!QFile::exists(data.filePath("opentrack-restore.json")));

    // Exercise a complete copy of the installed settings when supplied.
    if (argc == 2)
    {
        QDir source(app.arguments().at(1));
        QTemporaryDir copy;
        CHECK(copy.isValid());
        QDir sandbox(copy.path());
        CHECK(sandbox.mkdir("Settings"));
        const auto names = source.entryList({"*.settings.json"}, QDir::Files);
        CHECK(!names.isEmpty());
        for (const auto& name : names)
            CHECK(QFile::copy(source.filePath(name), sandbox.filePath("Settings/" + name)));
        gamehub_settings live(sandbox);
        CHECK(live.set_all(false).isEmpty());
        for (const auto& name : names)
        {
            QFile f(sandbox.filePath("Settings/" + name));
            CHECK(f.open(QIODevice::ReadOnly));
            CHECK(QJsonDocument::fromJson(f.readAll()).object()["isEnabled"] == false);
        }
        CHECK(live.set_all(true).isEmpty());
        for (const auto& name : names)
        {
            QFile f(sandbox.filePath("Settings/" + name)), original_file(source.filePath(name));
            CHECK(f.open(QIODevice::ReadOnly) && original_file.open(QIODevice::ReadOnly));
            auto expected = QJsonDocument::fromJson(original_file.readAll()).object();
            expected["isEnabled"] = true;
            CHECK(QJsonDocument::fromJson(f.readAll()).object() == expected);
        }
        std::printf("Verified both actions on %d profiles.\n", int(names.size()));
    }
    std::puts("Game Hub settings tests passed.");
}
