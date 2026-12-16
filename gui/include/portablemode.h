// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QString>

inline bool ChiakiPortableMode()
{
	return QFileInfo::exists(QDir(QCoreApplication::applicationDirPath()).filePath("portable.txt"));
}

inline QString ChiakiPortableDataDir()
{
	return QDir(QCoreApplication::applicationDirPath()).filePath("data");
}
