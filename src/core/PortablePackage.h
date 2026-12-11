#pragma once
#include <QString>

// Publish an extracted payload under the stable portable launcher and
// atomically select it after every package file has been copied.
bool applyPortablePackage(const QString &source, const QString &destination, QString &error);
