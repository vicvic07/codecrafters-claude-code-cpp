#include <cstdlib>
#include <iostream>
#include <string>

#include <cpr/cpr.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;
std::string getNextWord(const std::string &input, int &pos, const char *ch)
{
    std::string ret="";
    while (pos<input.size() && strchr(ch, input[pos]))
        ++pos;
    while (pos<input.size() && !strchr(ch, input[pos]))
        ret.append(1, input[pos++]);
    return ret;
}
int main(int argc, char* argv[]) {
    if (argc < 3 || std::string(argv[1]) != "-p") {
        std::cerr << "Expected first argument to be '-p'" << std::endl;
        return 1;
    }

    std::string prompt = argv[2];
    json request_body = {
        {"model", "anthropic/claude-haiku-4.5"},
        {"messages", json::array({
            {{"role", "user"}, {"content", prompt}}
        })},
        {"tools", json::array({
            {
                {"type", "function"},
                {"function",
                    {
                        {"name", "Read"},
                        {"description", "Read and return the contents of a file"},
                        {"parameters",
                            {
                                {"type", "object"},
                                {"properties",
                                    {
                                        {
                                            "file_path",
                                            {
                                                {"type", "string"},
                                                {"description", "The path to the file to read"}
                                            }
                                        }
                                    }
                                },
                                {"required", json::array({
                                    "file_path"
                                })}
                            }
                        }
                    }
                }
            }
        })}
    };
    if (prompt.empty()) {
        std::cerr << "Prompt must not be empty" << std::endl;
        return 1;
    }

    const char* api_key_env = std::getenv("OPENROUTER_API_KEY");
    const char* base_url_env = std::getenv("OPENROUTER_BASE_URL");

    std::string api_key = api_key_env ? api_key_env : "";
    std::string base_url = base_url_env ? base_url_env : "https://openrouter.ai/api/v1";

    if (api_key.empty()) {
        std::cerr << "OPENROUTER_API_KEY is not set" << std::endl;
        return 1;
    }
    while (true)
    {
        std::cerr << 1 << "\n";
        cpr::Response response = cpr::Post(
        cpr::Url{base_url + "/chat/completions"},
        cpr::Header{
            {"Authorization", "Bearer " + api_key},
            {"Content-Type", "application/json"}
        },
        cpr::Body{request_body.dump()}
    );
        if (response.status_code != 200) {
            std::cerr << "HTTP error: " << response.status_code << std::endl;
            return 1;
        }

        json result = json::parse(response.text);
        request_body["messages"].push_back(result["choices"][0]["message"]);
        if (!result.contains("choices") || result["choices"].empty()) {
            std::cerr << "No choices in response" << std::endl;
            return 1;
        }
        if (!result["choices"][0]["message"].contains("tool_calls") || result["choices"][0]["message"]["tool_calls"].empty())
        {
            std::cout << result["choices"][0]["message"]["content"].get<std::string>();
            break;
        }
            for (const auto& tool_calls : result["choices"][0]["message"]["tool_calls"])
            {
                std::string name=tool_calls["function"]["name"].get<std::string>();
                std::string args=tool_calls["function"]["arguments"].get<std::string>();
                std::string id=tool_calls["id"].get<std::string>();
                if (name=="Read")
                {
                    int pos=0;
                    std::string path=getNextWord(args, pos, ":");
                    path=getNextWord(args, pos, ": }");
                    path=path.substr(1, (int)path.size()-2);
                    FILE *f;
                    if (f=fopen(path.c_str(), "r"))
                    {
                        char buff[4096];
                        std::string file_contents;
                        while (ssize_t n=fread(buff, 1, sizeof(buff), f))
                        {
                            for (int i=0;i<n;i++)
                                file_contents.append(1, buff[i]);
                        }
                        std::cerr << file_contents << "\n";
                        json wr = {
                            {"role", "tool"},
                            {"tool_call_id", id},
                            {"content", file_contents}
                        };
                        request_body["messages"].push_back(wr);
                    }
                    else
                        std::cerr << "Could not open file " << path << "\n";
                }
            }
    }
    return 0;
}
