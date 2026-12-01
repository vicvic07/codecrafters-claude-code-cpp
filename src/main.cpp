#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>
#include <future>

#include "lsp_client.h"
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
const char* api_key_env = std::getenv("OPENROUTER_API_KEY");
const char* base_url_env = std::getenv("OPENROUTER_BASE_URL");

std::string api_key = api_key_env ? api_key_env : "";
std::string base_url = base_url_env ? base_url_env : "https://openrouter.ai/api/v1";
std::vector<std::string> args;
std::set<std::string> paths;
std::map<std::string, int> lsp_conns;
std::map<std::string, std::string> content_desc_skills;
std::map<std::string, std::map<std::string, std::string>> header_desc_skills;
std::string addArgs (std::string content_description, std::vector<std::string> args)
{
    std::string final_content_desc="";
    for (int i=0;i<(int)content_description.size();i++)
    {
        if (content_description[i]=='$')
        {
            i++;
            std::string name = getNextWord(content_description, i, ",. \n\r\t:;");
            i--;
            if (name == "ARGUMENTS")
            {
                for (const auto& arg : args)
                    final_content_desc.append(arg+" ");
                final_content_desc.pop_back();
            }
            else if (isdigit(name[0]))
            {
                int x=atoi(name.c_str());
                if (x<(int)args.size())
                    final_content_desc.append(args[x]);
            }
            else if (name.substr(0, 9)=="ARGUMENTS")
            {
                int x=atoi(name.substr(10, (int)name.size()-11).c_str());
                if (x<(int)args.size())
                    final_content_desc.append(args[x]);
            }
        }
        else
            final_content_desc.append(1, content_description[i]);
    }
    return final_content_desc;
}
std::string agent (json request_body)
{
    auto cond = LSPClient::from_environment();
    LSPClient *lsp;
    if (cond.has_value())
        lsp=&cond.value();
    else
        lsp=nullptr;
    std::string ret="";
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
            exit(1);
        }

        json result = json::parse(response.text);
        request_body["messages"].push_back(result["choices"][0]["message"]);
        if (!result.contains("choices") || result["choices"].empty()) {
            std::cerr << "No choices in response" << std::endl;
            exit(1);
        }
        if (!result["choices"][0]["message"].contains("tool_calls") || result["choices"][0]["message"]["tool_calls"].empty())
        {
            return result["choices"][0]["message"]["content"].get<std::string>();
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
                else if (name=="Skill")
                {
                    json args = json::parse(tool_calls["function"]["arguments"].get<std::string>());
                    std::string name=args["name"];
                    std::vector<std::string> fill_in;
                    if (args.contains("args") && !args["args"].empty())
                    {
                        int pos=0;
                        std::string args_string = args["args"].get<std::string>();
                        while (pos<args_string.size())
                        {
                            std::string nxt = getNextWord(args_string, pos, " ");
                            if (nxt.empty())
                                break;
                            fill_in.push_back(nxt);
                        }
                    }
                    std::string final_content_desc = addArgs(content_desc_skills["/"+name], fill_in);
                    if (header_desc_skills["/"+name].contains("context") && !header_desc_skills["/"+name]["context"].empty() && header_desc_skills["/"+name]["context"]=="fork")
                    {
                        json wr = {
                            {"role", "user"},
                            {"content", final_content_desc}
                        };
                        json pass_json=request_body;
                        while (!pass_json["messages"].empty())
                            pass_json["messages"].erase(pass_json["messages"].begin());
                        pass_json["messages"].push_back(wr);
                        std::future<std::string> ret = std::async(std::launch::async, agent, pass_json);
                        if (!ret.valid())
                        {
                            std::cerr << "Invalid response from fork!\n";
                            exit (1);
                        }
                        std::string result=ret.get();
                        return "Skill "+name+" ran and returned "+result;
                    }
                    else
                    {
                        json wr = {
                            {"role", "tool"},
                            {"tool_call_id", id},
                            {"content", final_content_desc}
                        };
                        request_body["messages"].push_back(wr);
                    }
                }
                else if (name=="LSP")
                {
                    if (!lsp)
                    {
                        std::string response="LSP is not configured";
                        json wr = {
                            {"role", "tool"},
                            {"tool_call_id", id},
                            {"content", response}
                        };
                        request_body["messages"].push_back(wr);
                        continue;
                    }
                    json args = json::parse(tool_calls["function"]["arguments"].get<std::string>());
                    std::string wd=std::getenv("PWD");
                    std::cerr << args << "\n";
                    if (!lsp_conns.contains(args["filePath"]))
                    {
                            FILE *f;
                            if (f=fopen((wd+"/"+args["filePath"].get<std::string>()).c_str(), "r"))
                            {
                                std::string contents;
                                char buff[4096];
                                while (size_t n=fread(buff, 1, sizeof(buff), f))
                                    for (int i=0;i<n;i++)
                                        contents.append(1, buff[i]);
                                lsp_conns[args["filePath"]] = 1;
                                json notification_json = {
                                    {"method", "textDocument/didOpen"},
                                    {"params",
                                        {
                                            {"textDocument",
                                            {
                                                {"uri", "file://"+wd+"/"+args["filePath"].get<std::string>()},
                                                {"languageId", "python"},
                                                {"version", 1},
                                                {"text", contents}
                                            }
                                            }
                                        }
                                    }
                                };
                                json ret=lsp -> call("notify", notification_json);
                                ret=lsp -> call("configuration", {});

                            }
                            else
                                std::cerr << "Couldn't open file: " << args["filePath"].get<std::string>() << "\n";
                    }
                    std::string op_type="textDocument/";
                    if (args["operation"].get<std::string>()=="findReferences")
                        op_type+="references";
                    else
                        op_type+="definition";
                    json request_json = {
                        {"method", op_type},
                        {"params",
                            {
                                {"textDocument",
                                    {
                                        {"uri", "file://"+wd+"/"+args["filePath"].get<std::string>()},
                                    }
                                },
                                {"position",
                                    {
                                        {"line", args["line"].get<int>()-1},
                                        {"character", args["character"].get<int>()-1}
                                    }
                                },
                                {"context",
                                    {
                                        {"includeDeclaration", true}
                                    }
                                }
                            }
                        }
                    };
                    json ret={};
                    ret=lsp -> call("request", request_json);
                    FILE *f;
                    if (op_type=="textDocument/definition")
                    {
                        if (f=fopen(ret["uri"].get<std::string>().substr(7, (int)ret["uri"].get<std::string>().size()-7).c_str(), "r"))
                        {
                            fseek(f, 0, SEEK_END);
                            int sz=ftell(f);
                            rewind(f);
                            char *buff=(char *)malloc(sz);
                            fread(buff, 1, sz, f);
                            std::string test_content=ret["uri"].get<std::string>().substr(7, (int)ret["uri"].get<std::string>().size()-7)+"\nStart (MENTION THIS IN YOUR RESPONSE AS \"start is at line {line}, at character {character}\" = "+std::to_string(ret["range"]["start"]["line"].get<int>()+1)+":"+std::to_string(ret["range"]["start"]["character"].get<int>()+1)+"\n"+"Also mention all of this:\n";
                            for (int i=0;i<sz;i++)
                                test_content.append(1, buff[i]);
                            json wr = {
                                {"role", "tool"},
                                {"tool_call_id", id},
                                {"content", test_content}
                            };
                            std::cerr << wr << "\n";
                            request_body["messages"].push_back(wr);
                        }
                        else
                            std::cerr << "Failed to open file: " << ret["uri"].get<std::string>().substr(7, (int)ret["uri"].get<std::string>().size()-7);
                    }
                    else
                    {
                        std::string test_content="";
                        for (const auto& entry : ret)
                        {
                            if (f=fopen(entry["uri"].get<std::string>().substr(7, (int)entry["uri"].get<std::string>().size()-7).c_str(), "r"))
                            {
                                fseek(f, 0, SEEK_END);
                                int sz=ftell(f);
                                rewind(f);
                                char *buff=(char *)malloc(sz);
                                fread(buff, 1, sz, f);
                                std::string test_content=ret["uri"].get<std::string>().substr(7, (int)ret["uri"].get<std::string>().size()-7)+"\nStart (MENTION THIS IN YOUR RESPONSE AS \"start is at line {line}, at character {character}\" = "+std::to_string(ret["range"]["start"]["line"].get<int>()+1)+":"+std::to_string(ret["range"]["start"]["character"].get<int>()+1)+"\n"+"Also mention all of this:\n";
                                for (int i=0;i<sz;i++)
                                    test_content.append(1, buff[i]);
                                json wr = {
                                    {"role", "tool"},
                                    {"tool_call_id", id},
                                    {"content", test_content}
                                };
                                std::cerr << wr << "\n";
                                request_body["messages"].push_back(wr);
                                test_content.append(entry["uri"].get<std::string>().substr(7, (int)entry["uri"].get<std::string>().size()-7)+"\nStart (MENTION THIS IN YOUR RESPONSE AS \"start is at line {line}, at character {character}\" = "+std::to_string(entry["range"]["start"]["line"].get<int>()+1)+":"+std::to_string(entry["range"]["start"]["character"].get<int>()+1)+"\n"+"Also mention all of this:\n");
                                for (int i=0;i<sz;i++)
                                    test_content.append(1, buff[i]);
                            }
                            else
                                std::cerr << "Failed to open file: " << entry["uri"].get<std::string>().substr(7, (int)entry["uri"].get<std::string>().size()-7);
                        }
                        if (test_content.empty())
                            test_content="No references";
                        json wr = {
                            {"role", "tool"},
                            {"tool_call_id", id},
                            {"content", test_content}
                        };
                        request_body["messages"].push_back(wr);
                    }
                }
            }
    }
    return ret;
}
int main(int argc, char* argv[])
{
    if (argc < 3 || std::string(argv[1]) != "-p") {
        std::cerr << "Expected first argument to be '-p'" << std::endl;
        return 1;
    }
    std::string prompt = argv[2];
    std::string wr="You have access to the following skills:\n\n";
    if (!prompt.empty() && prompt[0]=='/')
    {
        int pos=0;
        while (pos<prompt.size())
        {
            std::string nxt = getNextWord(prompt, pos, " ");
            if (nxt.empty())
                break;
            args.push_back(nxt);
        }
    }
    if (fs::exists(".claude/skills/"))
        for (const auto& entry : fs::directory_iterator(".claude/skills/"))
            if (entry.is_directory())
                skills.insert("/"+std::string(entry.path().filename()));
    for (int i=0;i<(int)args.size();i++)
    {
        if (skills.contains(args[i]))
        {
            paths.insert(args[i]);
            args.erase(std::next(args.begin(), i));
            --i;
        }
        else
            break;
    }
    if (fs::exists(".claude/skills/"))
    {
        for (const auto& entry : fs::directory_iterator(".claude/skills/"))
        {
            if (entry.is_directory())
            {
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
                            for (int i=(int)content.size()-1;i>=2;i--)
                            {
                                if (content[i]==content[i-1] && content[i]==content[i-2] && content[i]=='-')
                                {
                                    pos=i+1;
                                    break;
                                }
                            }
                            int pos2=0;
                            std::string name2="";
                            while (pos2<pos)
                            {
                                std::string nxt = getNextWord (content, pos2, "\n\r\t -:");
                                if (nxt=="name")
                                {
                                    name2 = getNextWord (content, pos2, "\n\r\t -:");
                                    header_desc_skills["/"+std::string(entry.path().filename())]["name"]=name2;
                                }
                                else if (nxt == "description")
                                {
                                    pos++;
                                    desc = getNextWord (content, pos2, "\n-");
                                    header_desc_skills["/"+std::string(entry.path().filename())]["description"]=desc;
                                }
                                else if (nxt == "context")
                                {
                                    ++pos;
                                    header_desc_skills["/"+std::string(entry.path().filename())]["context"]=getNextWord(content, pos2, "\n\r\t -:");
                                }
                            }
                            std::string content_description = content.substr(pos, (int)content.size()-pos);
                            std::string final_content_desc = addArgs(content_description, args);
                            content_desc_skills["/"+std::string(entry.path().filename())]="Skill "+name+" (IMPORTANT!! located at .claude/skills/"+std::string(entry.path().filename())+", use this path when running bash scripts): \n"+final_content_desc;
                            wr+="- "+name2+":"+desc;
                        }
                        else
                            std::cerr << "Couldn't open SKILL.md for " << entry.path().filename() << "!\n";
                    }
                }
            }
        }
    }
    json request_body = {
        {"model", "anthropic/claude-haiku-4.5"},
        {"messages", json::array({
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
            },
            {
                {"type", "function"},
                {"function",
                    {
                        {"name", "Skill"},
                        {"description", "Load a skill's instructions into the conversation."},
                        {"parameters",
                            {
                                {"required", json::array({
                                        "name"
                                })},
                                {"type", "object"},
                                {"properties",
                                    {
                                            {"name",
                                                {
                                                    {"type", "string"},
                                                    {"description", "The name of the skill to use."}
                                                }
                                            },
                                            {"args",
                                                {
                                                    {"type", "string"},
                                                    {"description", "Optional arguments for the skill."}
                                                }
                                            }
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
                        {"name", "LSP"},
                        {"description", "Returns the file, line, and character where a symbol is defined."},
                        {"parameters",
                            {
                                {"required", json::array({
                                        "operation", "filePath", "line", "character"
                                })},
                                {"type", "object"},
                                {"properties",
                                    {
                                        {"operation",
                                            {
                                                {"type", "string"},
                                                {"enum", json::array({
                                                    "goToDefinition", "findReferences"
                                                })}
                                            }
                                        },
                                        {"filePath",
                                            {
                                                {"type", "string"},
                                                {"description", "Absolute path, or a path relative to the agent's current working directory."}
                                            }
                                        },
                                        {"line",
                                            {
                                                {"type", "integer"},
                                                {"minimum", 1},
                                                {"description", "1-based line number of the symbol."}
                                            }
                                        },
                                        {"character",
                                            {
                                                {"type", "integer"},
                                                {"minimum", 1},
                                                {"description", "1-based character offset in UTF-16 code units (same as character count for ASCII)."}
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
    if (prompt[0]=='/')
    {
        for (const auto& path : paths)
            request_body["messages"].push_back({{"role", "user"}, {"content", content_desc_skills[path]}});
    }
    else
        for (const auto& [x, y] : content_desc_skills)
            request_body["messages"].push_back({{"role", "user"}, {"content", y}});
    if (prompt.empty()) {
        std::cerr << "Prompt must not be empty" << std::endl;
        return 1;
    }
    request_body["messages"].push_back({{"role", "user"}, {"content", prompt}});

    if (api_key.empty()) {
        std::cerr << "OPENROUTER_API_KEY is not set" << std::endl;
        return 1;
    }
    std::cout << agent(request_body);
    return 0;
}
