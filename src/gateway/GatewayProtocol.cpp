// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/gateway/GatewayProtocol.h"

#include <cctype>
#include <charconv>
#include <unordered_map>

namespace matching {

namespace {

struct JsonField {
    bool is_string{false};
    std::string raw;
};

void skip_ws(std::string_view s, std::size_t& pos) noexcept {
    while (pos < s.size() &&
           std::isspace(static_cast<unsigned char>(s[pos])) != 0) {
        ++pos;
    }
}

bool parse_json_string(std::string_view s, std::size_t& pos, std::string& out) {
    if (pos >= s.size() || s[pos] != '"') {
        return false;
    }
    ++pos;
    out.clear();
    while (pos < s.size()) {
        const char ch = s[pos++];
        if (ch == '"') {
            return true;
        }
        if (ch == '\\') {
            if (pos >= s.size()) {
                return false;
            }
            const char esc = s[pos++];
            switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                default:   return false;
            }
        } else {
            out.push_back(ch);
        }
    }
    return false;
}

// 轻量级扁平 JSON 对象解析器：支持任意键顺序、空白符与标准转义字符串/整数字面量
bool parse_flat_json_object(std::string_view s,
                            std::unordered_map<std::string, JsonField>& fields) {
    fields.clear();
    std::size_t pos = 0;
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '{') {
        return false;
    }
    ++pos;
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == '}') {
        ++pos;
        skip_ws(s, pos);
        return pos == s.size();
    }

    while (pos < s.size()) {
        skip_ws(s, pos);
        std::string key;
        if (!parse_json_string(s, pos, key)) {
            return false;
        }
        skip_ws(s, pos);
        if (pos >= s.size() || s[pos] != ':') {
            return false;
        }
        ++pos;
        skip_ws(s, pos);
        if (pos >= s.size()) {
            return false;
        }

        JsonField val;
        if (s[pos] == '"') {
            val.is_string = true;
            if (!parse_json_string(s, pos, val.raw)) {
                return false;
            }
        } else {
            val.is_string = false;
            const std::size_t start = pos;
            while (pos < s.size() && s[pos] != ',' && s[pos] != '}' &&
                   std::isspace(static_cast<unsigned char>(s[pos])) == 0) {
                ++pos;
            }
            if (pos == start) {
                return false;
            }
            val.raw = std::string(s.substr(start, pos - start));
        }

        fields[std::move(key)] = std::move(val);

        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < s.size() && s[pos] == '}') {
            ++pos;
            skip_ws(s, pos);
            return pos == s.size();
        }
        return false;
    }
    return false;
}

bool parse_u64_strict(const JsonField& f, std::uint64_t& out) noexcept {
    if (f.is_string || f.raw.empty() || f.raw[0] == '-') {
        return false;
    }
    const char* begin = f.raw.data();
    const char* end = begin + f.raw.size();
    const auto res = std::from_chars(begin, end, out);
    return res.ec == std::errc{} && res.ptr == end;
}

bool parse_i64_strict(const JsonField& f, std::int64_t& out) noexcept {
    if (f.is_string || f.raw.empty()) {
        return false;
    }
    const char* begin = f.raw.data();
    const char* end = begin + f.raw.size();
    const auto res = std::from_chars(begin, end, out);
    return res.ec == std::errc{} && res.ptr == end;
}

void append_escaped_json_string(std::string& out, std::string_view sv) {
    out.push_back('"');
    for (char ch : sv) {
        switch (ch) {
            case '"':  out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b");  break;
            case '\f': out.append("\\f");  break;
            case '\n': out.append("\\n");  break;
            case '\r': out.append("\\r");  break;
            case '\t': out.append("\\t");  break;
            default:
                if (static_cast<unsigned char>(ch) < 0x20U) {
                    out.push_back(' ');
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
}

void append_order_json(std::string& out, const Order& order) {
    out.append("{\"order_id\":");
    out.append(std::to_string(order.id));
    out.append(",\"account_id\":");
    out.append(std::to_string(order.account_id));
    out.append(",\"side\":\"");
    out.append(GatewayProtocol::side_to_string(order.side));
    out.append("\",\"price_cents\":");
    out.append(std::to_string(order.price_cents));
    out.append(",\"quantity\":");
    out.append(std::to_string(order.quantity));
    out.append(",\"filled\":");
    out.append(std::to_string(order.filled));
    out.append(",\"status\":\"");
    out.append(GatewayProtocol::order_status_to_string(order.status));
    out.append("\",\"sequence\":");
    out.append(std::to_string(order.sequence));
    out.push_back('}');
}

GatewayParseResult make_parse_error(std::string req_id,
                                    std::string_view code,
                                    std::string_view msg) {
    GatewayParseResult r;
    r.ok = false;
    r.request_id = std::move(req_id);
    r.error_code = std::string(code);
    r.error_message = std::string(msg);
    return r;
}

} // namespace

GatewayParseResult GatewayProtocol::parse_request(std::string_view json_text) {
    std::unordered_map<std::string, JsonField> fields;
    if (!parse_flat_json_object(json_text, fields)) {
        return make_parse_error("", "BadJson", "Invalid flat JSON object");
    }

    std::string req_id;
    const auto req_it = fields.find("request_id");
    if (req_it != fields.end() && req_it->second.is_string) {
        req_id = req_it->second.raw;
    }

    const auto op_it = fields.find("op");
    if (op_it == fields.end() || !op_it->second.is_string || op_it->second.raw.empty()) {
        return make_parse_error(req_id, "MissingField", "Missing string field 'op'");
    }
    const std::string& op_str = op_it->second.raw;

    if (op_str == "ping") {
        GatewayParseResult res;
        res.ok = true;
        res.request_id = req_id;
        res.request.op = GatewayOp::Ping;
        res.request.request_id = req_id;
        return res;
    }

    if (req_id.empty()) {
        return make_parse_error("", "MissingField", "Missing non-empty 'request_id'");
    }

    const auto sym_it = fields.find("symbol");
    if (sym_it == fields.end() || !sym_it->second.is_string || sym_it->second.raw.empty()) {
        return make_parse_error(req_id, "MissingField", "Missing non-empty 'symbol'");
    }

    if (op_str == "submit") {
        const auto cid_it = fields.find("client_order_id");
        if (cid_it == fields.end() || !cid_it->second.is_string || cid_it->second.raw.empty()) {
            return make_parse_error(req_id, "MissingField", "Missing non-empty 'client_order_id'");
        }

        const auto oid_it = fields.find("order_id");
        const auto aid_it = fields.find("account_id");
        const auto side_it = fields.find("side");
        const auto price_it = fields.find("price_cents");
        const auto qty_it = fields.find("quantity");
        if (oid_it == fields.end() || aid_it == fields.end() || side_it == fields.end() ||
            price_it == fields.end() || qty_it == fields.end()) {
            return make_parse_error(
                req_id, "MissingField",
                "Submit requires order_id, account_id, side, price_cents, quantity");
        }

        Order order;
        if (!parse_u64_strict(oid_it->second, order.id) || order.id == 0U) {
            return make_parse_error(req_id, "InvalidField", "Invalid positive integer 'order_id'");
        }
        if (!parse_u64_strict(aid_it->second, order.account_id) || order.account_id == 0U) {
            return make_parse_error(req_id, "InvalidField", "Invalid positive integer 'account_id'");
        }
        if (!side_it->second.is_string) {
            return make_parse_error(req_id, "InvalidField", "Field 'side' must be string");
        }
        if (side_it->second.raw == "buy" || side_it->second.raw == "BUY" ||
            side_it->second.raw == "Buy") {
            order.side = Side::Buy;
        } else if (side_it->second.raw == "sell" || side_it->second.raw == "SELL" ||
                   side_it->second.raw == "Sell") {
            order.side = Side::Sell;
        } else {
            return make_parse_error(req_id, "InvalidField", "Field 'side' must be 'buy' or 'sell'");
        }

        if (!parse_i64_strict(price_it->second, order.price_cents) || order.price_cents <= 0) {
            return make_parse_error(req_id, "InvalidField", "Invalid positive integer 'price_cents'");
        }
        if (!parse_i64_strict(qty_it->second, order.quantity) || order.quantity <= 0) {
            return make_parse_error(req_id, "InvalidField", "Invalid positive integer 'quantity'");
        }

        GatewayParseResult res;
        res.ok = true;
        res.request_id = req_id;
        res.request.op = GatewayOp::Submit;
        res.request.request_id = req_id;
        res.request.symbol = sym_it->second.raw;
        res.request.client_order_id = cid_it->second.raw;
        res.request.order = order;
        return res;
    }

    if (op_str == "cancel") {
        const auto oid_it = fields.find("order_id");
        if (oid_it == fields.end()) {
            return make_parse_error(req_id, "MissingField", "Cancel requires 'order_id'");
        }
        std::uint64_t cancel_id = 0;
        if (!parse_u64_strict(oid_it->second, cancel_id) || cancel_id == 0U) {
            return make_parse_error(req_id, "InvalidField", "Invalid positive integer 'order_id'");
        }

        GatewayParseResult res;
        res.ok = true;
        res.request_id = req_id;
        res.request.op = GatewayOp::Cancel;
        res.request.request_id = req_id;
        res.request.symbol = sym_it->second.raw;
        res.request.cancel_order_id = cancel_id;
        return res;
    }

    return make_parse_error(req_id, "UnsupportedOp", "Unsupported 'op' value");
}

std::string GatewayProtocol::serialize_submit_response(std::string_view request_id,
                                                       std::string_view symbol,
                                                       const SubmitResult& result) {
    std::string out;
    out.reserve(256U + result.trades.size() * 140U);
    out.append("{\"ok\":");
    out.append(result.ok() ? "true" : "false");
    out.append(",\"op\":\"submit\",\"request_id\":");
    append_escaped_json_string(out, request_id);
    out.append(",\"symbol\":");
    append_escaped_json_string(out, symbol);
    out.append(",\"error\":\"");
    out.append(trading_error_to_string(result.error));
    out.append("\",\"order\":");
    append_order_json(out, result.order);
    out.append(",\"trades\":[");
    for (std::size_t i = 0; i < result.trades.size(); ++i) {
        if (i > 0U) {
            out.push_back(',');
        }
        const Trade& t = result.trades[i];
        out.append("{\"trade_id\":");
        out.append(std::to_string(t.id));
        out.append(",\"buy_order_id\":");
        out.append(std::to_string(t.buy_order_id));
        out.append(",\"sell_order_id\":");
        out.append(std::to_string(t.sell_order_id));
        out.append(",\"buyer_account_id\":");
        out.append(std::to_string(t.buyer_account_id));
        out.append(",\"seller_account_id\":");
        out.append(std::to_string(t.seller_account_id));
        out.append(",\"price_cents\":");
        out.append(std::to_string(t.price_cents));
        out.append(",\"quantity\":");
        out.append(std::to_string(t.quantity));
        out.push_back('}');
    }
    out.append("]}");
    return out;
}

std::string GatewayProtocol::serialize_cancel_response(std::string_view request_id,
                                                       std::string_view symbol,
                                                       const CancelResult& result) {
    std::string out;
    out.reserve(256U);
    out.append("{\"ok\":");
    out.append(result.ok() ? "true" : "false");
    out.append(",\"op\":\"cancel\",\"request_id\":");
    append_escaped_json_string(out, request_id);
    out.append(",\"symbol\":");
    append_escaped_json_string(out, symbol);
    out.append(",\"error\":\"");
    out.append(trading_error_to_string(result.error));
    out.append("\",\"order\":");
    append_order_json(out, result.order);
    out.push_back('}');
    return out;
}

std::string GatewayProtocol::serialize_pong_response(std::string_view request_id) {
    std::string out;
    out.reserve(96U);
    out.append("{\"ok\":true,\"op\":\"pong\",\"request_id\":");
    append_escaped_json_string(out, request_id);
    out.push_back('}');
    return out;
}

std::string GatewayProtocol::serialize_error_response(std::string_view request_id,
                                                      std::string_view error_code,
                                                      std::string_view message) {
    std::string out;
    out.reserve(160U);
    out.append("{\"ok\":false,\"op\":\"error\",\"request_id\":");
    append_escaped_json_string(out, request_id);
    out.append(",\"error\":");
    append_escaped_json_string(out, error_code);
    out.append(",\"message\":");
    append_escaped_json_string(out, message);
    out.push_back('}');
    return out;
}

std::string_view GatewayProtocol::trading_error_to_string(TradingError error) noexcept {
    switch (error) {
        case TradingError::None:                 return "None";
        case TradingError::InvalidOrder:         return "InvalidOrder";
        case TradingError::AccountNotFound:      return "AccountNotFound";
        case TradingError::InsufficientCash:     return "InsufficientCash";
        case TradingError::InsufficientPosition: return "InsufficientPosition";
        case TradingError::DuplicateOrder:       return "DuplicateOrder";
        case TradingError::OrderNotFound:        return "OrderNotFound";
        case TradingError::OrderNotActive:       return "OrderNotActive";
        case TradingError::SettlementFailed:     return "SettlementFailed";
        case TradingError::RequestPending:       return "RequestPending";
        case TradingError::RequestConflict:      return "RequestConflict";
    }
    return "Unknown";
}

std::string_view GatewayProtocol::order_status_to_string(OrderStatus status) noexcept {
    switch (status) {
        case OrderStatus::New:             return "New";
        case OrderStatus::PartiallyFilled: return "PartiallyFilled";
        case OrderStatus::Filled:          return "Filled";
        case OrderStatus::Cancelled:       return "Cancelled";
        case OrderStatus::Rejected:        return "Rejected";
    }
    return "Unknown";
}

std::string_view GatewayProtocol::side_to_string(Side side) noexcept {
    return (side == Side::Buy) ? "buy" : "sell";
}

} // namespace matching
