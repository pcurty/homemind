#pragma once

#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "message.hpp"

namespace pqxx {
class connection;
}

namespace homemind::gateway {

using Item = std::variant<ReadingRow, TruthEventRow>;

class DbWriter {
public:
    explicit DbWriter(std::string url);
    ~DbWriter();
    DbWriter(const DbWriter&) = delete;
    DbWriter& operator=(const DbWriter&) = delete;

    /// (Re)connects if needed. Returns false (and logs) when the database is unreachable.
    bool ensure_connected();
    [[nodiscard]] bool connected() const;

    /// Writes one batch in a single transaction. Throws on failure; the connection is then dropped so that
    /// the next call reconnects.
    void write(const std::vector<Item>& batch);

private:
    std::string url_;
    std::unique_ptr<pqxx::connection> conn_;
};

}
