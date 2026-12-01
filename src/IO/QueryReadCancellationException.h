#pragma once

#include <Common/Exception.h>

namespace DB
{

/// Thrown at the cancellation boundary of a query-owned storage read.
/// The code may be a stored application error, so the type carries its provenance.
class QueryReadCancellationException final : public Exception
{
public:
    explicit QueryReadCancellationException(const Exception & exception) : Exception(exception) {}

    QueryReadCancellationException * clone() const override { return new QueryReadCancellationException(*this); }
    void rethrow() const override { throw *this; } /// NOLINT(bugprone-exception-copy-constructor-throws,cert-err60-cpp)
};

}
