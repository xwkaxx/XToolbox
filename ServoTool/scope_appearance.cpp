#include "scope_appearance.h"
#include "servo_paths.h"
#include <Windows.h>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include "../ThirdParty/nlohmann/json.hpp"

namespace servo_tool {
namespace {
const char* const colorKeys[]={"background","frame","x_background","x_grid","x_text",
    "y_background","y_grid","y_text","legend_background","legend_text","cursor_a","cursor_b","crosshair"};
static_assert(std::size(colorKeys)==static_cast<size_t>(ScopeColor::Count));
}
ScopeAppearance::ScopeAppearance() : colors{{
    {0.015f,0.02f,0.025f,1}, {0.06f,0.07f,0.09f,1},
    {0.06f,0.07f,0.09f,1}, {0.22f,0.25f,0.28f,1}, {0.8f,0.83f,0.88f,1},
    {0.06f,0.07f,0.09f,1}, {0.22f,0.25f,0.28f,1}, {0.8f,0.83f,0.88f,1},
    {0.08f,0.09f,0.12f,1}, {0.9f,0.92f,0.95f,1},
    {1,0.85f,0.2f,1}, {0.2f,0.85f,1,1}, {0.75f,0.8f,0.85f,1}
}} {}
ScopeAppearance ScopeAppearance::Light() {
    ScopeAppearance result;
    result.colors={{{1,1,1,1},{0.94f,0.95f,0.97f,1},
        {0.94f,0.95f,0.97f,1},{0.75f,0.78f,0.82f,1},{0.12f,0.15f,0.2f,1},
        {0.94f,0.95f,0.97f,1},{0.75f,0.78f,0.82f,1},{0.12f,0.15f,0.2f,1},
        {0.96f,0.97f,0.98f,1},{0.12f,0.15f,0.2f,1},
        {0.65f,0.3f,0,1},{0,0.35f,0.7f,1},{0.3f,0.35f,0.4f,1}}};
    return result;
}
bool ScopeAppearance::IsValid() const {
    if(font<0||font>2||fontSize<10||fontSize>28)return false;
    for(const auto& color:colors)
        if(!std::isfinite(color.x)||!std::isfinite(color.y)||!std::isfinite(color.z)||
            color.x<0||color.x>1||color.y<0||color.y>1||color.z<0||color.z>1||color.w!=1)return false;
    return true;
}
std::filesystem::path ScopeAppearancePath() {
    const auto directory = ServoConfigDirectory();
    return directory.empty() ? directory : directory / L"scope-appearance.json";
}
bool LoadScopeAppearance(const std::filesystem::path& path,ScopeAppearance& appearance,std::string& error) {
    appearance=ScopeAppearance{};error.clear();
    std::error_code ec;
    if(path.empty()){error="无法确定背景设置文件的位置。";return false;}
    const bool exists=std::filesystem::exists(path,ec);
    if(!ec&&!exists)return true;
    if(ec||std::filesystem::file_size(path,ec)>16384||ec){error="无法读取背景设置文件，已使用默认配色。";return false;}
    try {
        std::ifstream input(path,std::ios::binary);
        const auto json=nlohmann::json::parse(input);
        if(json.at("version")!=1)throw std::runtime_error("version");
        ScopeAppearance loaded;
        const auto& font=json.at("font");const auto& size=json.at("font_size");
        if(!font.is_number_integer()||!size.is_number_integer()||font<0||font>2||size<10||size>28)
            throw std::runtime_error("font");
        loaded.font=font.get<int>();loaded.fontSize=size.get<int>();
        const auto& colors=json.at("colors");
        for(size_t i=0;i<loaded.colors.size();++i) {
            const auto& rgb=colors.at(colorKeys[i]);
            if(!rgb.is_array()||rgb.size()!=3)throw std::runtime_error("color");
            loaded.colors[i]=ImVec4(rgb[0].get<float>(),rgb[1].get<float>(),rgb[2].get<float>(),1);
        }
        if(!loaded.IsValid())throw std::runtime_error("range");
        appearance=loaded;return true;
    } catch(const std::exception&) {
        error="背景设置文件无效，已使用默认配色；原文件未修改，可重新设置并保存。";return false;
    }
}
bool SaveScopeAppearance(const std::filesystem::path& path,const ScopeAppearance& appearance,std::string& error) {
    error.clear();
    if(path.empty()||!appearance.IsValid()){error="背景设置或保存路径无效。";return false;}
    nlohmann::ordered_json colors=nlohmann::ordered_json::object();
    for(size_t i=0;i<appearance.colors.size();++i) {
        const auto& c=appearance.colors[i];colors[colorKeys[i]]={c.x,c.y,c.z};
    }
    const nlohmann::ordered_json json={{"version",1},{"font",appearance.font},{"font_size",appearance.fontSize},{"colors",colors}};
    std::error_code ec;
    if(!path.parent_path().empty())std::filesystem::create_directories(path.parent_path(),ec);
    if(ec){error="无法创建背景设置目录，请检查写入权限。";return false;}
    auto temporary=path;temporary+=L".tmp";
    std::ofstream output(temporary,std::ios::binary|std::ios::trunc);
    output<<json.dump(2)<<'\n';output.close();
    if(!output||!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        error="背景设置保存失败，请检查写入权限或磁盘空间；原配置未被替换。";return false;
    }
    return true;
}
}
