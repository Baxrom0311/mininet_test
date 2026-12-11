// Catch2 does not know how to print a QString, so a failing comparison of two of them says
// `{?} == {?}`, which is the least useful thing a test can tell you. Four lines fix that for
// every test in this directory, and for any editor's tests that include this header.
#pragma once

#include <QString>
#include <QStringList>
#include <catch2/catch_tostring.hpp>
#include <string>

namespace Catch {

template <>
struct StringMaker<QString> {
    static std::string convert(const QString& s) { return '"' + s.toStdString() + '"'; }
};

template <>
struct StringMaker<QStringList> {
    static std::string convert(const QStringList& list) {
        std::string out = "{";
        for (qsizetype i = 0; i < list.size(); ++i) {
            if (i != 0) out += ", ";
            out += '"' + list.at(i).toStdString() + '"';
        }
        return out + "}";
    }
};

}  // namespace Catch
