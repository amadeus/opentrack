#pragma once

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

class gamehub_settings
{
    QDir dir;

    static bool save(const QString& path, const QByteArray& bytes)
    {
        QSaveFile out(path);
        return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
    }

    static bool valid_name(const QString& name)
    {
        static const QRegularExpression re(R"(^[0-9]+\.settings\.json\z)");
        return re.match(name).hasMatch();
    }

    QString read(const QString& name, QByteArray& bytes, QJsonObject& obj) const
    {
        QFile file(dir.filePath(name));
        if (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly))
            return "Cannot read Game Hub settings " + name;
        bytes = file.readAll();
        obj = QJsonDocument::fromJson(bytes).object();
        if (file.error() != QFile::NoError || !obj["isEnabled"].isBool() ||
            obj["id"].toInteger(-1) != name.section('.', 0, 0).toLongLong())
            return "Unrecognized Game Hub settings " + name;
        return {};
    }

    QString set_enabled(const QString& name, bool on)
    {
        QByteArray bytes;
        QJsonObject obj;
        if (auto err = read(name, bytes, obj); !err.isEmpty())
            return err;
        if (obj["isEnabled"].toBool() == on)
            return {};

        // A profile can contain several nested isEnabled fields. Accept a
        // token replacement only if it changes exactly the root property.
        obj["isEnabled"] = on;
        static const QRegularExpression flag(R"("isEnabled"\s*:\s*(true|false))");
        const auto text = QString::fromLatin1(bytes); // 1:1 byte offsets, including UTF-8
        auto matches = flag.globalMatch(text);
        while (matches.hasNext())
        {
            const auto m = matches.next();
            auto updated = bytes;
            updated.replace(m.capturedStart(1), m.capturedLength(1), on ? "true" : "false");
            if (QJsonDocument::fromJson(updated).object() != obj)
                continue;
            QFile check(dir.filePath(name));
            if (!check.open(QIODevice::ReadOnly) || check.readAll() != bytes)
                return "Game Hub settings changed during update of " + name;
            check.close();
            if (!save(dir.filePath(name), updated))
                return "Cannot update Game Hub settings " + name;
            return {};
        }
        return "Cannot locate Game Hub integration switch in " + name;
    }

public:
    explicit gamehub_settings(const QDir& data) : dir(data.filePath("Settings")) {}

    QString set_all(bool on)
    {
        if (!dir.exists() || !dir.isReadable())
            return "Game Hub settings are unavailable.";

        // Validate the whole batch before writing. Only changed flags need rollback.
        QStringList changes;
        int count = 0;
        for (const auto& name : dir.entryList({"*.settings.json"}, QDir::Files))
        {
            if (!valid_name(name))
                continue;
            ++count;
            QByteArray bytes;
            QJsonObject obj;
            if (auto err = read(name, bytes, obj); !err.isEmpty())
                return err;
            if (obj["isEnabled"].toBool() != on)
                changes.append(name);
        }
        if (!count)
            return "No Game Hub app settings found.";

        for (qsizetype i = 0; i < changes.size(); ++i)
        {
            auto err = set_enabled(changes[i], on);
            if (err.isEmpty())
                continue;
            while (i > 0)
            {
                const auto rollback = set_enabled(changes[--i], !on);
                if (!rollback.isEmpty())
                    err += "\nRollback failed: " + rollback;
            }
            return err;
        }
        return {};
    }
};
