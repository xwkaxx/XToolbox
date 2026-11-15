/**
 * @file jsonc_merge.cpp
 * @brief 基于文本位置的 JSONC 合并；重复键、歧义身份与重叠修改均返回冲突。
 */
#include "jsonc_merge.h"
#include "../../ThirdParty/nlohmann/json.hpp"
#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

namespace xtoolbox::cmakeforge
{
    namespace
    {
        using Json = nlohmann::ordered_json;
        struct Node
        {
            Json value;
            std::size_t begin = 0, end = 0, member_begin = 0;
            std::size_t comma = std::string::npos;
            std::vector<Node> children;
            std::vector<std::string> keys;
        };

        class Parser
        {
        public:
            Parser(const std::string& text, bool comments) : text_(text), comments_(comments) {}
            Node Parse()
            {
                if (text_.compare(0, 3, "\xef\xbb\xbf") == 0) position_ = 3;
                auto node = Value(0);
                Space();
                if (position_ != text_.size()) throw std::runtime_error("Unexpected trailing JSON content");
                return node;
            }
        private:
            const std::string& text_;
            bool comments_;
            std::size_t position_ = 0;
            void Space()
            {
                for (;;)
                {
                    while (position_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[position_]))) ++position_;
                    if (!comments_) return;
                    if (text_.compare(position_, 2, "//") == 0)
                    {
                        const auto end = text_.find('\n', position_ + 2);
                        position_ = end == std::string::npos ? text_.size() : end + 1;
                    }
                    else if (text_.compare(position_, 2, "/*") == 0)
                    {
                        const auto end = text_.find("*/", position_ + 2);
                        if (end == std::string::npos) throw std::runtime_error("Unclosed JSON comment");
                        position_ = end + 2;
                    }
                    else return;
                }
            }
            void Expect(char character)
            {
                Space();
                if (position_ == text_.size() || text_[position_++] != character)
                    throw std::runtime_error("Invalid JSON structure");
            }
            std::string String()
            {
                Space();
                const auto start = position_;
                Expect('"');
                while (position_ < text_.size())
                {
                    const char c = text_[position_++];
                    if (c == '\\') { if (position_ < text_.size()) ++position_; }
                    else if (c == '"') return Json::parse(text_.substr(start, position_ - start)).get<std::string>();
                }
                throw std::runtime_error("Unclosed JSON string");
            }
            Node Value(unsigned depth)
            {
                if (depth > 128) throw std::runtime_error("JSON nesting limit exceeded");
                Space();
                Node node;
                node.begin = position_;
                if (position_ == text_.size()) throw std::runtime_error("Missing JSON value");
                const char c = text_[position_];
                if (c == '{' || c == '[')
                {
                    const bool object = c == '{';
                    const char close = object ? '}' : ']';
                    node.value = object ? Json::object() : Json::array();
                    ++position_;
                    Space();
                    while (position_ < text_.size() && text_[position_] != close)
                    {
                        const auto member = position_;
                        std::string key;
                        if (object)
                        {
                            key = String();
                            if (node.value.contains(key)) throw std::runtime_error("Duplicate JSON key: " + key);
                            Expect(':');
                        }
                        auto child = Value(depth + 1);
                        child.member_begin = member;
                        if (object) { node.value[key] = child.value; node.keys.push_back(key); }
                        else node.value.push_back(child.value);
                        Space();
                        if (position_ < text_.size() && text_[position_] == ',')
                        {
                            child.comma = position_++;
                            Space();
                            if (!comments_ && position_ < text_.size() && text_[position_] == close)
                                throw std::runtime_error("Trailing comma in strict JSON");
                        }
                        else if (position_ == text_.size() || text_[position_] != close)
                            throw std::runtime_error("Missing JSON comma");
                        node.children.push_back(std::move(child));
                    }
                    Expect(close);
                }
                else if (c == '"') node.value = String();
                else
                {
                    while (position_ < text_.size() && !std::isspace(static_cast<unsigned char>(text_[position_])) &&
                        std::string(",]} /").find(text_[position_]) == std::string::npos) ++position_;
                    node.value = Json::parse(text_.substr(node.begin, position_ - node.begin));
                    if (!node.value.is_primitive()) throw std::runtime_error("Invalid JSON scalar");
                }
                node.end = position_;
                return node;
            }
        };

        // ordered_json's object equality is order sensitive; configuration equality is not.
        bool Equal(const Json& a, const Json& b)
        {
            return nlohmann::json(a) == nlohmann::json(b);
        }
        using Value = std::optional<Json>;
        bool Equal(const Value& a, const Value& b)
        {
            return a.has_value() == b.has_value() && (!a || Equal(*a, *b));
        }
        Value Get(const Json& object, const std::string& key)
        {
            return object.contains(key) ? Value(object.at(key)) : std::nullopt;
        }
        bool Named(const Json& array)
        {
            if (!array.is_array()) return false;
            std::set<std::string> names;
            for (const auto& item : array)
            {
                if (!item.is_object() || !item.contains("name") || !item["name"].is_string()) return false;
                if (!names.insert(item["name"].get<std::string>()).second)
                    throw std::runtime_error("Duplicate configuration name");
            }
            return true;
        }
        Json Index(const Json& array)
        {
            Json index = Json::object();
            for (const auto& item : array) index[item["name"].get<std::string>()] = item;
            return index;
        }

        Value Merge(const Value& base, const Value& current, const Value& next, const std::string& path,
            bool keep_developer_edits)
        {
            if (Equal(current, next) || Equal(base, next)) return current;
            if (Equal(base, current)) return next;
            if (base && current && next && base->is_object() && current->is_object() && next->is_object())
            {
                Json result = *current;
                std::set<std::string> keys;
                for (const auto& item : base->items()) keys.insert(item.key());
                for (const auto& item : next->items()) keys.insert(item.key());
                for (const auto& key : keys)
                {
                    const auto value = Merge(Get(*base, key), Get(*current, key), Get(*next, key), path + "/" + key, keep_developer_edits);
                    if (value) result[key] = *value;
                    else result.erase(key);
                }
                return result;
            }
            if (base && current && next && Named(*base) && Named(*current) && Named(*next))
            {
                auto b = Index(*base), c = Index(*current), n = Index(*next);
                // The generator owns one debugger slot. Its display name changes with
                // the selected server; match the previous name, never an array index.
                if (path == "/configurations" && base->size() == 1 && next->size() == 1)
                {
                    const auto old_name = (*base)[0]["name"].get<std::string>();
                    const auto new_name = (*next)[0]["name"].get<std::string>();
                    if (old_name != new_name)
                    {
                        if (!c.contains(old_name) || c.contains(new_name))
                            throw std::runtime_error("Debugger identity changed or name collision: " + path);
                        n = Json::object();
                        n[old_name] = (*next)[0];
                    }
                }
                // Removed names plus unknown names may be a user rename; don't silently
                // recreate the old item when the generator also changed that array.
                for (const auto& item : b.items())
                    if (!c.contains(item.key()))
                        for (const auto& user : c.items())
                            if (!b.contains(user.key())) throw std::runtime_error("Ambiguous renamed configuration: " + path);
                const auto result = Merge(Value(b), Value(c), Value(n), path, keep_developer_edits);
                Json array = Json::array();
                for (const auto& item : result->items()) array.push_back(item.value());
                return array;
            }
            if (keep_developer_edits) return current;
            throw std::runtime_error("Both developer and generator changed " + (path.empty() ? std::string("document") : path));
        }

        struct Edit { std::size_t begin, end; std::string text; };
        std::string Comments(const std::string& text, std::size_t begin, std::size_t end)
        {
            std::string comments;
            for (auto pos = begin; pos < end;)
            {
                if (text[pos] == '"')
                {
                    ++pos;
                    while (pos < end)
                    {
                        const char c = text[pos++];
                        if (c == '\\' && pos < end) ++pos;
                        else if (c == '"') break;
                    }
                }
                else if (text.compare(pos, 2, "//") == 0 || text.compare(pos, 2, "/*") == 0)
                {
                    const bool line = text[pos + 1] == '/';
                    auto finish = text.find(line ? "\n" : "*/", pos + 2);
                    finish = finish == std::string::npos ? end : (std::min)(end, finish + (line ? 1 : 2));
                    comments += text.substr(pos, finish - pos);
                    if (comments.empty() || comments.back() != '\n') comments += '\n';
                    pos = finish;
                }
                else ++pos;
            }
            return comments;
        }
        void Render(const std::string& text, const Node& node, const Json& desired, std::vector<Edit>& edits)
        {
            if (Equal(node.value, desired)) return;
            const bool object = node.value.is_object() && desired.is_object();
            const bool named = Named(node.value) && Named(desired);
            if (!object && !named)
            {
                edits.push_back({node.begin, node.end, Comments(text, node.begin, node.end) + desired.dump(4)});
                return;
            }
            Json next = object ? desired : Index(desired);
            std::vector<std::string> keys = node.keys;
            if (named)
                for (const auto& child : node.children) keys.push_back(child.value["name"].get<std::string>());
            // Preserve comments inside the one debugger item whose generated name changed.
            if (named)
            {
                std::vector<std::string> removed, added;
                for (const auto& key : keys) if (!next.contains(key)) removed.push_back(key);
                for (const auto& item : next.items())
                    if (std::find(keys.begin(), keys.end(), item.key()) == keys.end()) added.push_back(item.key());
                if (removed.size() == 1 && added.size() == 1)
                {
                    next[removed[0]] = next[added[0]];
                    next.erase(added[0]);
                }
            }
            std::vector<std::size_t> kept;
            for (std::size_t i = 0; i < keys.size(); ++i)
            {
                const auto& child = node.children[i];
                if (next.contains(keys[i]))
                {
                    kept.push_back(i);
                    Render(text, child, next[keys[i]], edits);
                    next.erase(keys[i]);
                }
                else
                {
                    edits.push_back({child.member_begin, child.end, Comments(text, child.member_begin, child.end)});
                    if (child.comma != std::string::npos) edits.push_back({child.comma, child.comma + 1, ""});
                }
            }
            for (std::size_t k = 0; k < kept.size(); ++k)
            {
                const auto& child = node.children[kept[k]];
                const bool need_comma = k + 1 < kept.size() || !next.empty();
                if (need_comma && child.comma == std::string::npos) edits.push_back({child.end, child.end, ","});
                if (!need_comma && child.comma != std::string::npos) edits.push_back({child.comma, child.comma + 1, ""});
            }
            if (!next.empty())
            {
                const std::string newline = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
                const auto line = text.rfind('\n', node.begin);
                std::string indent;
                for (auto i = line == std::string::npos ? 0 : line + 1; i < node.begin && (text[i] == ' ' || text[i] == '\t'); ++i)
                    indent += text[i];
                std::string insertion = newline;
                std::size_t index = 0;
                for (const auto& item : next.items())
                {
                    insertion += indent + "    ";
                    if (object) insertion += Json(item.key()).dump() + ": ";
                    insertion += item.value().dump(4);
                    if (++index != next.size()) insertion += ',';
                    insertion += newline;
                }
                insertion += indent;
                edits.push_back({node.end - 1, node.end - 1, insertion});
            }
        }
    }

    bool NormalizeJsonConfiguration(const std::string& current, std::string& json, std::string& error)
    {
        try { json = Parser(current, true).Parse().value.dump(); return true; }
        catch (const std::exception& exception) { error = exception.what(); return false; }
    }

    bool MergeJsonConfiguration(const std::string& baseline, const std::string& current,
        const std::string& generated, bool allow_comments, std::string& merged, std::string& error,
        bool keep_developer_edits)
    {
        try
        {
            const auto base = Parser(baseline, allow_comments).Parse();
            const auto local = Parser(current, allow_comments).Parse();
            const auto next = Parser(generated, allow_comments).Parse();
            if (!base.value.is_object() || !local.value.is_object() || !next.value.is_object())
                throw std::runtime_error("Configuration must be a JSON object");
            // Validate names even when an entire document would take a fast path.
            for (const auto* value : {&base.value, &local.value, &next.value})
                for (const char* key : {"configurations", "configurePresets", "buildPresets"})
                    if (value->contains(key)) Named(value->at(key));
            const auto desired = Merge(Value(base.value), Value(local.value), Value(next.value), "", keep_developer_edits);
            std::vector<Edit> edits;
            Render(current, local, *desired, edits);
            std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.begin > b.begin; });
            merged = current;
            for (const auto& edit : edits) merged.replace(edit.begin, edit.end - edit.begin, edit.text);
            if (!Equal(Parser(merged, allow_comments).Parse().value, *desired))
                throw std::runtime_error("Lossless JSON edit validation failed");
            return true;
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            return false;
        }
    }
}
