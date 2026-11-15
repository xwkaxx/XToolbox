#include "scope_appearance_ui.h"
#include <Windows.h>
#include <algorithm>

namespace servo_tool {
namespace {
ScopeAppearance saved, draft;
bool editing=false,openRequested=false;
std::string notice,saveError;
ImFont* fonts[3]{};
const char* const fontNames[]={"思源黑体（默认）","宋体","微软雅黑"};

void ColorRow(const char* label,ScopeColor field) {
    ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();ImGui::PushID(static_cast<int>(field));
    auto& color=draft.Color(field);
    const float side=ImGui::GetFrameHeight();
    if(ImGui::ColorButton("##palette",color,ImGuiColorEditFlags_NoTooltip,ImVec2(side,side)))ImGui::OpenPopup("colors");
    if(ImGui::IsItemHovered())ImGui::SetTooltip("选择常用色板或展开自定义颜色");
    if(ImGui::BeginPopup("colors")) {
        ImGui::TextUnformatted(label);
        // Grayscale plus five saturation/value rows: selectable swatches, like a desktop color palette.
        for(int row=0;row<6;++row)for(int col=0;col<8;++col) {
            ImVec4 swatch(1,1,1,1);
            if(row==0)swatch.x=swatch.y=swatch.z=float(col)/7;
            else ImGui::ColorConvertHSVtoRGB(float(col)/8,row>=4?0.3f:0.85f,row==1?0.45f:row==2?0.7f:1,swatch.x,swatch.y,swatch.z);
            // Make the final row a different set of pastel shades.
            if(row==5)ImGui::ColorConvertHSVtoRGB(float(col)/8,0.15f,0.9f,swatch.x,swatch.y,swatch.z);
            ImGui::PushID(row*8+col);
            if(col)ImGui::SameLine();
            if(ImGui::ColorButton("##swatch",swatch,ImGuiColorEditFlags_NoTooltip,ImVec2(side,side))) {color=swatch;ImGui::CloseCurrentPopup();}
            ImGui::PopID();
        }
        if(ImGui::Button("此项默认颜色")){color=ScopeAppearance{}.Color(field);ImGui::CloseCurrentPopup();}
        if(ImGui::CollapsingHeader("更多颜色…")) {
            ImGui::SetNextItemWidth(side*10);
            ImGui::ColorPicker3("##custom",&color.x,ImGuiColorEditFlags_DisplayRGB|ImGuiColorEditFlags_DisplayHex|ImGuiColorEditFlags_NoSidePreview);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();ImGui::SetNextItemWidth(-1);
    ImGui::ColorEdit3("##hex",&color.x,ImGuiColorEditFlags_DisplayHex|ImGuiColorEditFlags_NoSmallPreview|ImGuiColorEditFlags_NoPicker|ImGuiColorEditFlags_NoOptions);
    ImGui::PopID();
}
void Section(const char* name) {
    ImGui::TableNextRow();ImGui::TableNextColumn();
    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,ImGui::GetColorU32(ImGuiCol_Header));
    ImGui::TextUnformatted(name);
}
ImFont* SelectedFont() {
    const int selected=CurrentScopeAppearance().font;
    return fonts[selected]?fonts[selected]:ImGui::GetIO().FontDefault;
}
}
void InitializeScopeAppearance() {
    LoadScopeAppearance(ScopeAppearancePath(),saved,notice);
    fonts[0]=ImGui::GetIO().FontDefault;
    wchar_t windows[32768];const UINT length=GetWindowsDirectoryW(windows,32768);
    if(length>0&&length<32768) {
        const wchar_t* const files[]={L"simsun.ttc",L"msyh.ttc"};
        for(int i=0;i<2;++i) {
            const auto path=std::filesystem::path(windows)/L"Fonts"/files[i];std::error_code ec;
            if(std::filesystem::is_regular_file(path,ec))fonts[i+1]=ImGui::GetIO().Fonts->AddFontFromFileTTF(path.u8string().c_str());
        }
    }
    if(!fonts[saved.font])notice="选定的图表字体不可用，暂用默认字体；可在背景设置中重新选择。";
}
const ScopeAppearance& CurrentScopeAppearance() {return editing?draft:saved;}
const std::string& ScopeAppearanceNotice() {return notice;}
void PushScopePlotFont() {ImGui::PushFont(SelectedFont(),float(CurrentScopeAppearance().fontSize));}
void OpenScopeAppearanceSettings() {if(!editing){draft=saved;saveError.clear();editing=true;openRequested=true;}}
void DrawScopeAppearanceSettings() {
    if(openRequested){ImGui::OpenPopup("背景设置##scope-appearance");openRequested=false;}
    const auto* vp=ImGui::GetMainViewport();
    const float scale=ImGui::GetFontSize()/18;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x+vp->WorkSize.x*0.5f,vp->WorkPos.y+vp->WorkSize.y*0.5f),ImGuiCond_Appearing,ImVec2(0.5f,0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(570*scale,vp->WorkSize.x-24),std::min(680*scale,vp->WorkSize.y-36)),ImGuiCond_Appearing);
    bool open=true;
    // Keep the real waveform's colors visible while previewing; the modal still captures input.
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg,ImVec4(0,0,0,0));
    if(ImGui::BeginPopupModal("背景设置##scope-appearance",&open,ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("修改即时预览；保存后下次启动自动恢复，取消恢复原设置。后台采集继续运行。");
        if(ImGui::Button("深色配色")) {const auto defaults=ScopeAppearance{};draft.colors=defaults.colors;}
        ImGui::SameLine();if(ImGui::Button("浅色配色"))draft.colors=ScopeAppearance::Light().colors;
        const float footer=ImGui::GetFrameHeightWithSpacing()+ImGui::GetTextLineHeightWithSpacing()*3;
        if(ImGui::BeginTable("appearance-properties",2,ImGuiTableFlags_BordersInnerV|ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY,ImVec2(0,std::max(100.0f,ImGui::GetContentRegionAvail().y-footer)))) {
            ImGui::TableSetupColumn("项目",ImGuiTableColumnFlags_WidthStretch,0.45f);
            ImGui::TableSetupColumn("颜色 / 设置",ImGuiTableColumnFlags_WidthStretch,0.55f);
            Section("背景");
            ColorRow("波形背景",ScopeColor::Background);ColorRow("图表外框",ScopeColor::Frame);
            Section("X 轴");
            ColorRow("坐标区背景",ScopeColor::XBackground);ColorRow("网格颜色",ScopeColor::XGrid);ColorRow("文字颜色",ScopeColor::XText);
            Section("Y 轴（Y1 / Y2 / Y3）");
            ColorRow("坐标区背景",ScopeColor::YBackground);ColorRow("网格颜色",ScopeColor::YGrid);ColorRow("文字颜色",ScopeColor::YText);
            Section("图例");
            ColorRow("图例背景",ScopeColor::LegendBackground);ColorRow("图例文字",ScopeColor::LegendText);
            Section("游标");
            ColorRow("游标 A",ScopeColor::CursorA);ColorRow("游标 B",ScopeColor::CursorB);ColorRow("悬停十字线",ScopeColor::Crosshair);
            Section("图表字体（坐标与图例共用）");
            ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted("字体");ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);
            if(ImGui::BeginCombo("##plot-font",fontNames[draft.font])) {
                for(int i=0;i<3;++i) {
                    ImGui::BeginDisabled(!fonts[i]);if(ImGui::Selectable(fontNames[i],draft.font==i))draft.font=i;ImGui::EndDisabled();
                }
                ImGui::EndCombo();
            }
            ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted("字号（10～28）");ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);
            if(ImGui::InputInt("##plot-font-size",&draft.fontSize))draft.fontSize=std::clamp(draft.fontSize,10,28);
            ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted("字体预览");ImGui::TableNextColumn();
            PushScopePlotFont();ImGui::TextUnformatted("时间 / s · 电压 23.45 V");ImGui::PopFont();
            ImGui::EndTable();
        }
        if(!saveError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(0.8f,0.15f,0.1f,1));
            ImGui::TextWrapped("%s",saveError.c_str());ImGui::PopStyleColor();
        }
        else ImGui::TextDisabled("点击色块选择色板；可直接输入 #RRGGBB。吸附标记沿用通道颜色。");
        if(ImGui::Button("默认设置"))draft=ScopeAppearance{};
        ImGui::SameLine();
        if(ImGui::Button("保存",ImVec2(80*scale,0))) {
            if(SaveScopeAppearance(ScopeAppearancePath(),draft,saveError)) {saved=draft;editing=false;notice.clear();ImGui::CloseCurrentPopup();}
        }
        ImGui::SameLine();if(ImGui::Button("取消",ImVec2(80*scale,0))) {editing=false;ImGui::CloseCurrentPopup();}
        if(ImGui::IsKeyPressed(ImGuiKey_Escape)&&!ImGui::IsAnyItemActive()) {editing=false;ImGui::CloseCurrentPopup();}
        ImGui::EndPopup();
    }
    if(!open)editing=false;
    ImGui::PopStyleColor();
}
}
