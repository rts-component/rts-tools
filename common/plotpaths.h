#ifndef PLOTPATHS_H
#define PLOTPATHS_H

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

// 两个可执行文件的名字带平台后缀：Windows 是 .exe，其它平台没有后缀。
inline QString plotExecutableName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("rts-plot.exe");
#else
    return QStringLiteral("rts-plot");
#endif
}

inline QString toolsExecutableName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("rts-tools.exe");
#else
    return QStringLiteral("rts-tools");
#endif
}

inline QString flasherCliExecutableName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("Flasher_cli.exe");
#else
    return QStringLiteral("Flasher_cli");
#endif
}

inline QString mapperExecutableName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("mapper_cli.exe");
#else
    return QStringLiteral("mapper_cli");
#endif
}

inline QString plotExecutablePath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(plotExecutableName());
}

// 正常情况下命令行工具与主程序装在同一个目录；若不在，再查 PATH 里的安装链接。
inline QString siblingExecutablePath(const QString &name)
{
    const QString local = QDir(QCoreApplication::applicationDirPath()).filePath(name);
    if (QFileInfo::exists(local))
        return local;
    const QString found = QStandardPaths::findExecutable(name);
    return found.isEmpty() ? local : found;
}

inline QString flasherCliExecutablePath()
{
    return siblingExecutablePath(flasherCliExecutableName());
}

inline QString mapperExecutablePath()
{
    return siblingExecutablePath(mapperExecutableName());
}

// 可写数据目录（logs / settings / run）。默认是可执行文件目录，便于随程序拷贝；
// AppImage 的挂载目录、deb 安装到 /usr/bin 后的目录都是只读的，此时改用用户数据目录。
inline QString appDataDir()
{
    if (!qEnvironmentVariableIsEmpty("APPIMAGE")
            || !QFileInfo(QCoreApplication::applicationDirPath()).isWritable()) {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                + QStringLiteral("/rts-tools");
        QDir().mkpath(dir);
        return dir;
    }
    return QCoreApplication::applicationDirPath();
}

#endif // PLOTPATHS_H
