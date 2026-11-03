#include <cstdlib>
#include <iostream>
#include <string>
#include <unistd.h>

#include <cpr/cpr.h>
#include <nlohmann/json.hpp>

using json = nlohmann::json;
namespace fs = std::filesystem;
std::set<std::string> skills;
std::string arguments="";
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
    std::string wr="You have access to the following skills:\n\n";
    if (fs::exists(".claude/skills/"))
    {
        for (const auto& entry : fs::directory_iterator(".claude/skills/"))
        {
            if (entry.is_directory())
            {
                std::cerr << entry.path() << "\n";
                for (const auto& file : fs::directory_iterator(entry.path()))
                {
                    if (file.is_regular_file() && file.path().filename()=="SKILL.md")
                    {
                        FILE *f;
                        if (f=fopen((".claude/skills/"+std::string(entry.path().filename())+"/"+std::string(file.path().filename())).c_str(), "r"))
                        {
                            std::string content="";
                            char buff[4096];
                            while (ssize_t n = fread(buff, 1, sizeof(buff), f))
                            {
                                for (int i=0;i<n;i++)
                                    content.append(1, buff[i]);
                            }
                            std::string name="";
                            std::string desc="";
                            int pos=0;
                            while (pos<content.size())
                            {
                                std::string nxt = getNextWord (content, pos, "\n\r\t -:");
                                if (nxt=="name")
                                    name = getNextWord (content, pos, "\n\r\t -:");
                                else if (nxt == "description")
                                {
                                    ++pos;
                                    desc = getNextWord (content, pos, "-");
                                }
                            }
                            wr+="- "+name+":"+desc;
                            skills.insert(name);
                        }
                        else
                            std::cerr << "Couldn't open SKILL.md for " << entry.path().filename() << "!\n";
                    }
                }
            }
        }
    }
    if (!prompt.empty() && prompt[0]=='/')
    {
        std::vector<std::string> paths;
        int pos=0;
        std::vector<std::string> args;
        while (pos<prompt.size())
        {
            std::string nxt = getNextWord(prompt, pos, " ");
            if (nxt.empty())
                break;
            if (nxt[0]=='/')
            {
                if (skills.contains(nxt.substr(1, (int)nxt.size()-1)))
                    paths.push_back(nxt);
                else
                    args.push_back(nxt);
            }
            else
                args.push_back(nxt);
        }
        prompt=".claude/skills"+paths[0]+"/SKILL.md";
    }
    json request_body = {
        {"model", "anthropic/claude-haiku-4.5"},
        {"messages", json::array({
            {{"role", "user"}, {"content", prompt}},
            {{"role", "system"}, {"content", wr}}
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
            },
            {
                {"type", "function"},
                {"function",
                    {
                        {"name", "Write"},
                        {"description", "Write content to a file"},
                        {"parameters",
                            {
                                {"required", json::array({
                                        "file_path", "content"
                                })},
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
                                {"content",
                                    {
                                        {"type", "string"},
                                        {"description", "The content to write to the file"}
                                    }
                                }
                            }
                        }
                    }
                }
            },
            {
                {"type", "function"},
                {"function",
                    {
                        {"name", "Bash"},
                        {"description", "Execute a shell command"},
                        {"parameters",
                            {
                                {"required", json::array({
                                        "command"
                                })},
                                {"type", "object"},
                                {"properties",
                                    {
                                        {"command",
                                            {
                                                {"type", "string"},
                                                {"description", "The command to execute"}
                                            }
                                        }
                                    }
                                }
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
                std::string id=tool_calls["id"].get<std::string>();
                if (name=="Read")
                {
                    json args = json::parse(tool_calls["function"]["arguments"].get<std::string>());
                    std::string path=args["file_path"].get<std::string>();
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
                else if (name=="Write")
                {
                    json args = json::parse(tool_calls["function"]["arguments"].get<std::string>());
                    std::string path=args["file_path"].get<std::string>();
                    std::string content=args["content"].get<std::string>();
                    std::ofstream g(path);
                    g.write(content.c_str(), content.size());
                    json wr = {
                        {"role", "tool"},
                        {"tool_call_id", id},
                        {"content", "Wrote the received content to the specified file"}
                    };
                    request_body["messages"].push_back(wr);
                }
                else if (name=="Bash")
                {
                    json args = json::parse(tool_calls["function"]["arguments"].get<std::string>());
                    std::string command = args["command"];
                    FILE* f=popen (command.c_str(), "r");
                    std::string ret;
                    char buff[4096];
                    while (ssize_t n=fread (buff, 1, sizeof(buff), f))
                    {
                        for (int i=0;i<n;i++)
                            ret.append(1, buff[i]);
                    }
                    json wr = {
                        {"role", "tool"},
                        {"tool_call_id", id},
                        {"content", ret}
                    };
                    request_body["messages"].push_back(wr);
                }
            }
    }
    return 0;
}
