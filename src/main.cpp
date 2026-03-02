#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/screen.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <clip.h>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <chrono>
#include <memory>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cstdio>

using namespace ftxui;
namespace fs = std::filesystem;

// 定义支持的内容类型
enum class ContentType {
    Text,   // 普通文本
    Files,  // 普通文件或文件夹
    Image,  // 图片文件
    Empty   // 空状态
};

struct ClipboardEntry {
    ContentType type;
    std::string summary;    
    std::string detail;     
    std::string filename;   
    size_t data_hash;       
};

struct AppContext {
    std::vector<ClipboardEntry> history;
    std::vector<std::string> menu_entries; 
    int selected = 0;                      
    
    ClipboardEntry current_entry = {ContentType::Empty, "等待捕获...", "", "无", 0};
    std::mutex mtx;
    bool running = true;
    std::string status_msg = " 准备就绪 "; 
};

// 检查是否为图片扩展名
bool is_image_extension(const std::string& filename) {
    static const std::vector<std::string> extensions = {
        ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".svg", ".tiff"
    };
    std::string ext = fs::path(filename).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return std::find(extensions.begin(), extensions.end(), ext) != extensions.end();
}

// 清洗路径字符串
std::string trim_path(std::string s) {
    s.erase(s.find_last_not_of(" \n\r\t") + 1);
    s.erase(0, s.find_first_not_of(" \n\r\t"));
    return s;
}

// 核心功能：解析路径并判定类型
std::pair<std::string, ContentType> parse_path_info(const std::string& raw_path) {
    try {
        std::string p = raw_path;
        size_t first_newline = p.find_first_of("\r\n");
        if (first_newline != std::string::npos) p = p.substr(0, first_newline);

        p = trim_path(p);
        if (p.find("file://") == 0) p = p.substr(7);
        
        // 解码 URL 编码
        auto decode_url = [](std::string& str) {
            std::string res;
            for (size_t i = 0; i < str.length(); ++i) {
                if (str[i] == '%' && i + 2 < str.length()) {
                    int value;
                    std::stringstream ss;
                    ss << std::hex << str.substr(i + 1, 2);
                    ss >> value;
                    res += static_cast<char>(value);
                    i += 2;
                } else {
                    res += str[i];
                }
            }
            str = res;
        };
        decode_url(p);
        
        fs::path fs_path(p);
        std::string fname = fs_path.filename().string();
        if (fname.empty()) fname = p; 

        if (is_image_extension(fname)) return {fname, ContentType::Image};
        return {fname, ContentType::Files};
    } catch (...) {
        return {"未知项目", ContentType::Files};
    }
}

// 辅助函数：通过系统命令强制设置多种文件相关的 MIME 类型
void set_clipboard_file_targets(const std::string& uri) {
    if (uri.empty()) return;

    // 清洗 URI，确保没有内部换行
    std::string clean_uri = uri;
    clean_uri.erase(std::remove(clean_uri.begin(), clean_uri.end(), '\n'), clean_uri.end());
    clean_uri.erase(std::remove(clean_uri.begin(), clean_uri.end(), '\r'), clean_uri.end());

    // 使用 printf 来代替 echo，因为 printf 处理特殊字符更稳定
    // 分别处理两个 Target，确保不会因为管道抢占导致数据为空
    char cmd[4096];
    
    // Target 1: text/uri-list (需要 \r\n 结尾)
    std::snprintf(cmd, sizeof(cmd), "printf '%s\\r\\n' | xclip -selection clipboard -t text/uri-list", clean_uri.c_str());
    std::system(cmd);

    // Target 2: x-special/gnome-copied-files (格式: copy\nfile://...)
    std::snprintf(cmd, sizeof(cmd), "printf 'copy\\n%s' | xclip -selection clipboard -t x-special/gnome-copied-files", clean_uri.c_str());
    std::system(cmd);
}

int main() {
    auto context = std::make_shared<AppContext>();
    auto screen = ScreenInteractive::Fullscreen();

    // 后台监听线程
    std::thread worker([context, &screen]() {
        while (context->running) {
            std::string text_content;
            if (clip::get_text(text_content) && !text_content.empty()) {
                size_t h = std::hash<std::string>{}(text_content);

                std::unique_lock<std::mutex> lock(context->mtx);
                if (h != context->current_entry.data_hash) {
                    ClipboardEntry detected;
                    detected.data_hash = h;
                    detected.detail = text_content;

                    bool is_path = (text_content.find("file://") == 0) || 
                                   (text_content.find("/") == 0 && text_content.find("\n") == std::string::npos);

                    if (is_path) {
                        auto [fname, type] = parse_path_info(text_content);
                        detected.type = type;
                        detected.filename = fname;
                        detected.summary = (type == ContentType::Image ? "🖼️ " : "📁 ") + fname;
                    } else {
                        detected.type = ContentType::Text;
                        detected.filename = "纯文本";
                        std::string short_text = text_content;
                        short_text.erase(std::remove(short_text.begin(), short_text.end(), '\n'), short_text.end());
                        if (short_text.length() > 40) short_text = short_text.substr(0, 37) + "...";
                        detected.summary = "📄 " + short_text;
                    }

                    context->current_entry = detected;
                    
                    // 检查重复并置顶
                    auto it = std::find_if(context->history.begin(), context->history.end(), [&](const ClipboardEntry& e){
                        return e.data_hash == h;
                    });

                    if (it != context->history.end()) {
                        size_t idx = std::distance(context->history.begin(), it);
                        context->history.erase(it);
                        context->menu_entries.erase(context->menu_entries.begin() + idx);
                    }

                    context->history.insert(context->history.begin(), detected);
                    context->menu_entries.insert(context->menu_entries.begin(), detected.summary);
                    
                    if (context->history.size() > 50) {
                        context->history.pop_back();
                        context->menu_entries.pop_back();
                    }
                    
                    context->status_msg = " 已捕获: " + detected.filename;
                    lock.unlock();
                    screen.PostEvent(Event::Custom);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(800)); 
        }
    });

    // 菜单配置
    auto menu_option = MenuOption();
    menu_option.on_enter = [&] {
        std::unique_lock<std::mutex> lock(context->mtx);
        if (context->selected >= 0 && context->selected < (int)context->history.size()) {
            // 获取并置顶
            ClipboardEntry entry = context->history[context->selected];
            context->history.erase(context->history.begin() + context->selected);
            context->menu_entries.erase(context->menu_entries.begin() + context->selected);
            
            context->history.insert(context->history.begin(), entry);
            context->menu_entries.insert(context->menu_entries.begin(), entry.summary);
            context->selected = 0; 

            std::string rollback_data = trim_path(entry.detail);
            bool is_file = (entry.type == ContentType::Files || entry.type == ContentType::Image);

            if (is_file) {
                if (rollback_data.find("file://") != 0) {
                    rollback_data = "file://" + rollback_data;
                }
                // 同步调用，确保数据写回后再更新状态
                set_clipboard_file_targets(rollback_data);
            } else {
                clip::set_text(entry.detail);
            }
            
            context->status_msg = " ✅ 已置顶并恢复: " + entry.filename;
        }
    };

    auto menu = Menu(&context->menu_entries, &context->selected, menu_option);

    // UI 渲染器
    auto renderer = Renderer(menu, [&]() -> Element {
        std::lock_guard<std::mutex> lock(context->mtx);
        
        std::string type_str = "无";
        Color type_color = Color::GrayDark;
        if (context->current_entry.type == ContentType::Text) { type_str = "文本"; type_color = Color::Green; }
        else if (context->current_entry.type == ContentType::Files) { type_str = "文件/目录"; type_color = Color::Yellow; }
        else if (context->current_entry.type == ContentType::Image) { type_str = "图片"; type_color = Color::Magenta; }

        auto preview_content = context->current_entry.detail;
        if (preview_content.length() > 150) preview_content = preview_content.substr(0, 150) + "...";

        return vbox(Elements{
            text(" 🛰️  ORBIT COPY - 稳定修复版 ") | center | bold | color(Color::Cyan) | border,
            vbox(Elements{
                hbox({ text(" 当前捕获: ") | bold, text(context->current_entry.filename) | color(Color::Cyan) }),
                hbox({ text(" 类型: ") | bold, text(type_str) | color(type_color) }),
                separator(),
                text(" 内容: " + preview_content) | dim
            }) | border,
            vbox({
                text(" 📜 历史记录 (Enter: 恢复并置顶) ") | hcenter | dim,
                separator(),
                menu->Render() | vscroll_indicator | frame | flex
            }) | border | flex,
            hbox(Elements{
                text(" " + context->status_msg) | color(Color::Black) | bgcolor(Color::White),
                filler(),
                text(" Q:退出 | Enter:恢复 ") | dim
            })
        });
    });

    auto component = CatchEvent(renderer, [&](Event event) {
        if (event == Event::Character('q') || event == Event::Escape) {
            context->running = false;
            screen.Exit(); 
            return true;
        }
        return false;
    });

    screen.Loop(component);
    if (worker.joinable()) worker.join();
    return 0;
}