#include "ui.h"
#include "session.h"
#include "signal_catalog.h"
#include "signal_profile_path.h"
#include "scope_csv.h"
#include "waveform_file.h"
#include "waveform_directory.h"
#include "scope_appearance_ui.h"
#include "../SerialTool/communication/serial_devices.h"
#include "imgui.h"
#include "implot.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <filesystem>
#include <string_view>
#include <limits>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <algorithm>

namespace servo_tool {
namespace {
std::unique_ptr<Session> session;
std::string fileNotice;

struct DialogApartment {
    HRESULT result = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~DialogApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
struct FileChoice {
    std::filesystem::path path;
    UINT filter = 1;
};
bool ChooseFile(const wchar_t* title,const COMDLG_FILTERSPEC* types,UINT typeCount,bool saving,
                const std::filesystem::path& directory,FileChoice& choice,std::string& error) {
    const auto failed = [&] {
        error = saving ? "无法打开保存窗口" : "无法打开文件选择窗口";
        return false;
    };
    DialogApartment apartment;
    if (FAILED(apartment.result) && apartment.result != RPC_E_CHANGED_MODE) return failed();
    Microsoft::WRL::ComPtr<IFileDialog> dialog;
    if (FAILED(CoCreateInstance(saving ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
        nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(dialog.GetAddressOf())))) return failed();

    FILEOPENDIALOGOPTIONS options{};
    if (FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST |
                                  (saving ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST))) ||
        FAILED(dialog->SetFileTypes(typeCount,types)) ||
        FAILED(dialog->SetFileTypeIndex(1)) ||
        FAILED(dialog->SetTitle(title))) return failed();
    if (saving && (FAILED(dialog->SetFileName(L"servo-scope")) ||
                   FAILED(dialog->SetDefaultExtension(L"tsv")))) return failed();

    if (!directory.empty()) {
        Microsoft::WRL::ComPtr<IShellItem> folder;
        if (FAILED(SHCreateItemFromParsingName(directory.c_str(),nullptr,IID_PPV_ARGS(folder.GetAddressOf()))) ||
            FAILED(dialog->SetFolder(folder.Get()))) {
            error = "无法进入目录 · " + directory.u8string();
            return false;
        }
    }
    const HRESULT result = dialog->Show(GetActiveWindow());
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return false;
    if (FAILED(result)) return failed();
    Microsoft::WRL::ComPtr<IShellItem> file;
    PWSTR path = nullptr;
    if (FAILED(dialog->GetFileTypeIndex(&choice.filter)) ||
        FAILED(dialog->GetResult(file.GetAddressOf())) ||
        FAILED(file->GetDisplayName(SIGDN_FILESYSPATH,&path))) return failed();
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> selectedPath(path,&CoTaskMemFree);
    choice.path = selectedPath.get();
    return true;
}
void RememberDirectoryAfterSuccess(const std::filesystem::path& path) {
    if (!RememberWaveformDirectory(path))
        fileNotice += "（本次会话已记住波形目录，无法保存到下次启动）";
}
bool OpenWaveformDialog(Snapshot& record, std::filesystem::path& currentFile) {
    const COMDLG_FILTERSPEC types[] = {
        {L"波形记录和数据表 (*.tsv;*.txt;*.csv)",L"*.tsv;*.txt;*.csv"}, {L"所有文件 (*.*)",L"*.*"}
    };
    FileChoice choice;
    if (!ChooseFile(L"打开波形记录",types,_countof(types),false,WaveformDirectory(),choice,fileNotice)
        || !LoadWaveform(choice.path,record,fileNotice)) return false;
    currentFile = choice.path;
    fileNotice.clear();
    RememberDirectoryAfterSuccess(choice.path);
    return true;
}
void SaveWaveformDialog(const Snapshot& record) {
    const COMDLG_FILTERSPEC types[] = {
        {L"波形数据表 (*.tsv)",L"*.tsv"}, {L"逗号分隔表 (*.csv)",L"*.csv"}, {L"设备原始记录 (*.csv)",L"*.csv"}
    };
    FileChoice choice;
    if (!ChooseFile(L"保存当前波形",types,record.fileColumns.empty()?3u:2u,true,WaveformDirectory(),choice,fileNotice)) return;
    const bool saved = choice.filter == 3 ? SaveScopeCsv(choice.path,record,fileNotice)
                                          : SaveWaveformTable(choice.path,record,fileNotice);
    if (saved) {
        fileNotice = "已保存波形 · " + choice.path.filename().u8string();
        RememberDirectoryAfterSuccess(choice.path);
    }
}
}
void Shutdown() { session.reset(); }
namespace {
struct ScopeView {
    bool follow = true, autoY = true, full = false;
    bool snapHover = true;
    bool panTool = false;
    float seconds = 10;
    std::array<bool,16> visible;
    std::array<int,16> axes{};
    std::array<double,3> ySpan{{2,2,2}};
    std::array<ImVec4,16> colors;
    bool timeCursor[2]{}, valueCursor[2]{};
    double timePosition[2]{}, valuePosition[2]{};
    int cursorAxis=0;
    double menuX=0,menuY[3]{};
    bool rightClickStarted = false;
    ScopeView() {
        visible.fill(true);
        for (size_t c=0;c<colors.size();++c) {
            const float hue=float(c)*0.61803398875f;
            ImGui::ColorConvertHSVtoRGB(hue-std::floor(hue),0.65f,1,colors[c].x,colors[c].y,colors[c].z);
            colors[c].w=1;
        }
    }
};
const char* StateName(State state) {
    switch(state) {
    case State::Connecting:return "连接中";
    case State::Idle:return "就绪";
    case State::Starting:return "配置中";
    case State::Sampling:return "采集中";
    case State::Draining:return "排空中";
    case State::Error:return "通信异常";
    default:return "未连接";
    }
}
struct CaptureSelection {
    std::filesystem::path path = SignalProfilePath();
    std::shared_ptr<const SignalCatalog> catalog;
    std::array<uint16_t,16> ids{};
    int count = 1;
    std::string notice;

    CaptureSelection() { Load(path); }

    bool Load(const std::filesystem::path& source) {
        auto candidate = std::make_shared<SignalCatalog>();
        std::string error;
        if (!LoadSignalCatalog(source,*candidate,error)) {
            notice = source.filename().u8string() + " · " + error;
            return false;
        }

        std::array<uint16_t,16> mapped;
        for (size_t i=0;i<mapped.size();++i)
            mapped[i] = candidate->signals[i % candidate->signals.size()].id;
        int defaultCount = static_cast<int>(std::min<size_t>(4,candidate->signals.size()));
        if (!candidate->presets.empty()) {
            const auto& preset = candidate->presets.front().signals;
            std::copy(preset.begin(),preset.end(),mapped.begin());
            defaultCount = static_cast<int>(preset.size());
        }
        const bool keepChannels = catalog && std::any_of(ids.begin(),ids.begin()+count,
            [&](uint16_t id){return candidate->Find(id)!=nullptr;});
        if (keepChannels) {
            for (size_t i=0;i<mapped.size();++i) {
                if (candidate->Find(ids[i])) mapped[i] = ids[i];
            }
        } else count = defaultCount;
        ids = mapped;
        catalog = std::move(candidate);
        path = source;
        notice.clear();
        return true;
    }

    void SelectProject(const std::filesystem::path& source) {
        if (Load(source) && !RememberSignalProfilePath(source))
            notice = "配置已加载，但无法保存下次启动时使用的路径。";
    }
};

void DrawProfileSelector(CaptureSelection& selection,bool editable) {
    ImGui::BeginDisabled(!editable);
    if (ImGui::Button("选择信号配置…")) {
        const COMDLG_FILTERSPEC types[] = {{L"项目信号配置 (*.json)",L"*.json"}};
        auto folder = selection.path.parent_path();
        std::error_code ec;
        if (!std::filesystem::is_directory(folder,ec)) folder.clear();
        FileChoice choice;
        if (ChooseFile(L"选择项目信号配置",types,_countof(types),false,folder,choice,selection.notice))
            selection.SelectProject(choice.path);
    }
    ImGui::SameLine();
    if (ImGui::Button("重新加载")) selection.Load(selection.path);
    static const auto defaultPath = DefaultSignalProfilePath();
    if (selection.path != defaultPath) {
        ImGui::SameLine();
        if (ImGui::Button("通用伺服通道")) selection.SelectProject(defaultPath);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Text("当前项目  %s  ·  %s",selection.catalog?selection.catalog->name.c_str():"未加载",
        selection.path.filename().u8string().c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",selection.path.u8string().c_str());
    if (selection.catalog && selection.path == defaultPath) {
        ImGui::SameLine();
        ImGui::TextDisabled("预留信号需下位机绑定后采集");
    }
    if (!selection.notice.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(0.8f,0.2f,0.1f,1));
        ImGui::TextWrapped("%s",selection.notice.c_str());
        ImGui::PopStyleColor();
    }
}

std::string SignalDisplayName(const ProjectSignal& signal) {
    return signal.slot ? std::to_string(signal.slot) + " · " + signal.name : signal.name;
}

const ProjectSignal& SignalCombo(const SignalCatalog& catalog,uint16_t& choice) {
    const auto* selected = catalog.Find(choice);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##source",SignalDisplayName(*selected).c_str())) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(catalog.signals.size()));
        clipper.IncludeItemByIndex(static_cast<int>(selected-catalog.signals.data()));
        while (clipper.Step()) {
            for (int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
                const auto& signal=catalog.signals[i];
                char id[16];
                snprintf(id,sizeof(id),"0x%04X",static_cast<unsigned>(signal.id));
                const std::string label=std::string(id)+"  "+SignalDisplayName(signal)+" ["+signal.unit+"] · "+SignalTypeName(signal.encoding);
                ImGui::PushID(static_cast<int>(signal.id));
                if (ImGui::Selectable(label.c_str(),choice==signal.id)) {
                    choice=signal.id;
                    selected=&signal;
                }
                if (choice==signal.id) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }
    return *selected;
}
std::string AxisUnit(const Snapshot& data,const ScopeView& view,int axis) {
    const char* first=nullptr;
    for(size_t c=0;c<data.description.channels.size();++c) {
        if(!view.visible[c]||view.axes[c]!=axis)continue;
        const char* unit=data.ChannelUnit(c);
        if(first && std::string_view(first)!=unit)return "混合单位";
        first=unit;
    }
    return first && *first ? first : "原始值";
}
void DrawHoverReadout(const Snapshot& data,const ScopeView& view,const bool used[3]) {
    if(!ImPlot::IsPlotHovered()||ImGui::IsAnyItemActive()||ImGui::IsPopupOpen("measurement-cursors"))return;
    const auto mouse=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis_Y1);
    const auto mousePixel=ImGui::GetMousePos();
    const uint64_t latest=data.points.empty()?0:data.points.back().tick;
    const auto time=[&](const scope::Point& p){return p.tick==latest?0.0:-double(latest-p.tick)*data.description.tickNs/1e9;};
    const ImVec2 plotOrigin=ImPlot::GetPlotPos(),plotSize=ImPlot::GetPlotSize();
    size_t nearestPoint=0,nearestChannel=0;bool found=false;
    double distanceSquared=view.snapHover?std::numeric_limits<double>::infinity():144;
    // Inspect the samples bordering the mouse time. Do not interpolate invalid
    // values or fabricate a point in gaps; only actual nearby samples qualify.
    auto next=std::lower_bound(data.points.begin(),data.points.end(),mouse.x,
        [&](const scope::Point& p,double t){return time(p)<t;});
    const size_t index=size_t(next-data.points.begin());
    const size_t begin=index>0?index-1:0;
    const size_t end=std::min(data.points.size(),index+1);
    for(size_t p=begin;p<end;++p)for(size_t c=0;c<data.description.channels.size();++c) {
        if(!view.visible[c]||!(data.points[p].valid&(1u<<c)))continue;
        const auto pixel=ImPlot::PlotToPixels(time(data.points[p]),data.points[p].values[c],ImAxis_X1,ImAxis(ImAxis_Y1+view.axes[c]));
        if(!std::isfinite(pixel.x)||!std::isfinite(pixel.y)||pixel.x<plotOrigin.x||pixel.x>plotOrigin.x+plotSize.x||pixel.y<plotOrigin.y||pixel.y>plotOrigin.y+plotSize.y)continue;
        const double dx=pixel.x-mousePixel.x,dy=pixel.y-mousePixel.y;
        const double d=dx*dx+dy*dy;
        if(d<=distanceSquared){found=true;distanceSquared=d;nearestPoint=p;nearestChannel=c;}
    }
    ImVec2 crosshair=mousePixel;
    const bool snapped=view.snapHover&&found;
    if(found) {
        const auto& point=data.points[nearestPoint];
        const auto pixel=ImPlot::PlotToPixels(time(point),point.values[nearestChannel],ImAxis_X1,ImAxis(ImAxis_Y1+view.axes[nearestChannel]));
        ImPlot::PushPlotClipRect();
        ImPlot::GetPlotDrawList()->AddCircle(pixel,4,ImGui::ColorConvertFloat4ToU32(view.colors[nearestChannel]),12,2);
        ImPlot::PopPlotClipRect();
        if(snapped)crosshair=pixel;
    }
    ImPlot::PushPlotClipRect();
    const ImU32 crossColor=ImGui::ColorConvertFloat4ToU32(snapped?view.colors[nearestChannel]:CurrentScopeAppearance().Color(ScopeColor::Crosshair));
    ImPlot::GetPlotDrawList()->AddLine(ImVec2(crosshair.x,plotOrigin.y),ImVec2(crosshair.x,plotOrigin.y+plotSize.y),crossColor);
    ImPlot::GetPlotDrawList()->AddLine(ImVec2(plotOrigin.x,crosshair.y),ImVec2(plotOrigin.x+plotSize.x,crosshair.y),crossColor);
    ImPlot::PopPlotClipRect();
    ImGui::BeginTooltip();
    if(!snapped)ImGui::Text("鼠标位置  X = %.7g s",mouse.x);
    if(view.snapHover&&!found)ImGui::TextDisabled("当前位置附近无可见有效采样点，显示自由坐标");
    for(int axis=0;axis<3;++axis)if(!snapped&&used[axis]) {
        const double value=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis(ImAxis_Y1+axis)).y;
        ImGui::Text("Y%d = %.7g %s",axis+1,value,AxisUnit(data,view,axis).c_str());
    }
    if(found) {
        const auto& point=data.points[nearestPoint];
        if(!snapped)ImGui::Separator();
        ImGui::TextColored(view.colors[nearestChannel],"%s · CH%zu %s · Y%d",snapped?"已吸附采样点":"最近采样点",nearestChannel+1,data.ChannelName(nearestChannel),view.axes[nearestChannel]+1);
        ImGui::Text("X = %.7g s",time(point));
        ImGui::Text("Y = %.7g %s",point.values[nearestChannel],data.ChannelUnit(nearestChannel));
    }
    ImGui::EndTooltip();
}
bool DrawPlot(const Snapshot& data,ScopeView& view,bool fit,float height,bool showSamplePoints) {
    bool freezeDisplay=false;
    const auto& desc=data.description;
    std::vector<double> x; std::array<std::vector<double>,16> y;
    std::array<std::vector<double>,16> isolatedX, isolatedY;
    const double nan=std::numeric_limits<double>::quiet_NaN();
    const uint64_t latest=data.points.empty()?0:data.points.back().tick;
    for (size_t i=0;i<data.points.size();++i) {
        const auto& point=data.points[i];
        const double t=point.tick==latest?0.0:-double(latest-point.tick)*desc.tickNs/1e9;
        if (point.gap) {x.push_back(t);for(size_t c=0;c<desc.channels.size();++c)y[c].push_back(nan);}
        x.push_back(t);
        const unsigned before=i>0 && !point.gap ? data.points[i-1].valid : 0;
        const unsigned after=i+1<data.points.size() && !data.points[i+1].gap ? data.points[i+1].valid : 0;
        const unsigned isolated=showSamplePoints ? 0 : point.valid & ~(before|after);
        for(size_t c=0;c<desc.channels.size();++c) {
            y[c].push_back((point.valid & (1u<<c)) ? point.values[c] : nan);
            if(isolated & (1u<<c)) {
                isolatedX[c].push_back(t);
                isolatedY[c].push_back(point.values[c]);
            }
        }
    }
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x,height);
    const bool over=ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(origin,ImVec2(origin.x+size.x,origin.y+size.y));
    if (over && (ImGui::GetIO().MouseWheel!=0 || ImGui::GetIO().MouseWheelH!=0 ||
        ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2))) {
        view.follow=false;view.autoY=false;
    }
    const auto& appearance=CurrentScopeAppearance();
    PushScopePlotFont();
    ImPlot::PushStyleColor(ImPlotCol_FrameBg,appearance.Color(ScopeColor::Frame));
    ImPlot::PushStyleColor(ImPlotCol_PlotBg,appearance.Color(ScopeColor::Background));
    ImPlot::PushStyleColor(ImPlotCol_LegendBg,appearance.Color(ScopeColor::LegendBackground));
    ImPlot::PushStyleColor(ImPlotCol_LegendText,appearance.Color(ScopeColor::LegendText));
    ImPlot::PushStyleColor(ImPlotCol_InlayText,appearance.Color(ScopeColor::LegendText));
    ImPlot::PushStyleColor(ImPlotCol_Crosshairs,appearance.Color(ScopeColor::Crosshair));
    ImPlot::PushStyleColor(ImPlotCol_PlotBorder,appearance.Color(ScopeColor::YGrid));
    ImPlot::PushStyleColor(ImPlotCol_LegendBorder,appearance.Color(ScopeColor::YGrid));
    // The selected tool controls LMB; RMB is reserved for the cursor menu.
    const auto savedInput=ImPlot::GetInputMap();
    ImPlot::GetInputMap().Select=ImGuiMouseButton_Left;
    ImPlot::GetInputMap().Pan=view.panTool?ImGuiMouseButton_Left:ImGuiMouseButton_Middle;
    ImPlot::GetInputMap().SelectCancel=ImGuiMouseButton_Right;
    const ImPlotFlags plotFlags=ImPlotFlags_NoMenus|ImPlotFlags_NoMouseText|
        (view.panTool?ImPlotFlags_NoBoxSelect:ImPlotFlags_None);
    if (ImPlot::BeginPlot("##scope",ImVec2(-1,height),plotFlags)) {
        const auto yFlags=view.autoY&&!data.points.empty()?ImPlotAxisFlags_AutoFit:ImPlotAxisFlags_None;
        const auto setupAxis=[&](ImAxis axis,const char* label,ImPlotAxisFlags flags,bool horizontal) {
            ImPlot::PushStyleColor(ImPlotCol_AxisBg,appearance.Color(horizontal?ScopeColor::XBackground:ScopeColor::YBackground));
            ImPlot::PushStyleColor(ImPlotCol_AxisGrid,appearance.Color(horizontal?ScopeColor::XGrid:ScopeColor::YGrid));
            ImPlot::PushStyleColor(ImPlotCol_AxisTick,appearance.Color(horizontal?ScopeColor::XGrid:ScopeColor::YGrid));
            ImPlot::PushStyleColor(ImPlotCol_AxisText,appearance.Color(horizontal?ScopeColor::XText:ScopeColor::YText));
            ImPlot::SetupAxis(axis,label,flags);
            ImPlot::PopStyleColor(4);
        };
        setupAxis(ImAxis_X1,"相对最新采样 / s（最新 = 0）",ImPlotAxisFlags_None,true);
        setupAxis(ImAxis_Y1,"Y1",yFlags,false);
        bool used[3]={true,false,false};
        for(size_t c=0;c<desc.channels.size();++c) if(view.visible[c])used[view.axes[c]]=true;
        if(view.valueCursor[0]||view.valueCursor[1])used[view.cursorAxis]=true;
        if(used[1])setupAxis(ImAxis_Y2,"Y2",yFlags|ImPlotAxisFlags_Opposite,false);
        if(used[2])setupAxis(ImAxis_Y3,"Y3",yFlags|ImPlotAxisFlags_Opposite,false);
        if (fit) {
            // Center the retained time range, leaving equal margins. Latest tick
            // stays at time zero; only the viewport changes, never the samples.
            const double first=x.empty()?0:x.front();
            const double margin=first<0?-first*0.05:double(view.seconds)*0.5;
            ImPlot::SetupAxisLimits(ImAxis_X1,first-margin,margin,ImPlotCond_Always);
            for(int axis=0;axis<3;++axis) {
                if(!used[axis])continue;
                double low=std::numeric_limits<double>::infinity(),high=-low;
                for(size_t c=0;c<desc.channels.size();++c) {
                    if(!view.visible[c]||view.axes[c]!=axis)continue;
                    for(double value:y[c])if(std::isfinite(value)){low=std::min(low,value);high=std::max(high,value);}
                }
                if(!std::isfinite(low))continue;
                const double center=low+(high-low)*0.5;
                // Centering must not magnify ripple. Keep the previous scale,
                // give varying signals at least half a screen of headroom, and
                // reserve a 10% magnitude span for near-DC signals.
                const double span=std::max({view.ySpan[axis],2*(high-low),std::abs(center)*0.1,1e-6});
                ImPlot::SetupAxisLimits(ImAxis(ImAxis_Y1+axis),center-span*0.5,center+span*0.5,ImPlotCond_Always);
            }
        } else {
            ImPlot::SetupAxisLimits(ImAxis_X1,-double(view.seconds),0,view.follow?ImPlotCond_Always:ImPlotCond_Once);
            ImPlot::SetupAxisLimits(ImAxis_Y1,-1,1,ImPlotCond_Once);
        }
        ImPlot::SetupLegend(ImPlotLocation_NorthWest,ImPlotLegendFlags_Horizontal|ImPlotLegendFlags_NoButtons);
        for(size_t c=0;c<desc.channels.size();++c) {
            if(!view.visible[c])continue;
            ImPlot::SetAxes(ImAxis_X1,ImAxis(ImAxis_Y1+view.axes[c]));
            std::string label="CH"+std::to_string(c+1)+" "+data.ChannelName(c);
            if (*data.ChannelUnit(c)) label+=" ["+std::string(data.ChannelUnit(c))+"]";
            label+=" · Y"+std::to_string(view.axes[c]+1);
            ImPlotSpec style;style.LineColor=view.colors[c];style.LineWeight=1.5f;
            if (showSamplePoints) {
                style.Marker=ImPlotMarker_Circle;
                style.MarkerSize=3;
                style.MarkerLineColor=ImVec4(0,0,0,0);
            }
            ImPlot::PlotLine(label.c_str(),x.data(),y[c].data(),int(x.size()),style);
            if (!isolatedX[c].empty()) {
                style.Marker=ImPlotMarker_Circle;
                style.MarkerSize=3;
                style.MarkerFillColor=style.MarkerLineColor=view.colors[c];
                ImPlot::PlotScatter(label.c_str(),isolatedX[c].data(),isolatedY[c].data(),int(isolatedX[c].size()),style);
            }
        }
        if(data.points.empty())ImPlot::PlotText("打开波形文件，或连接设备开始采集",-view.seconds*0.5,0);
        ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);
        if(view.panTool && ImPlot::IsPlotHovered())
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            view.rightClickStarted=ImPlot::IsPlotHovered() && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const auto& io=ImGui::GetIO();
        if(view.rightClickStarted && ImPlot::IsPlotHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
            io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < io.MouseDragThreshold*io.MouseDragThreshold) {
            view.menuX=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis_Y1).x;
            for(int axis=0;axis<3;++axis)if(used[axis])view.menuY[axis]=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis(ImAxis_Y1+axis)).y;
            ImGui::OpenPopup("measurement-cursors");freezeDisplay=true;
        }
        if(ImGui::IsMouseReleased(ImGuiMouseButton_Right))view.rightClickStarted=false;
        if(ImGui::BeginPopup("measurement-cursors")) {
            ImGui::TextUnformatted("测量游标（左键拖动调整）");ImGui::Separator();
            for(int c=0;c<2;++c) {
                if(ImGui::MenuItem(c==0?"在此放置时间游标 A":"在此放置时间游标 B")) {
                    view.timePosition[c]=view.menuX;view.timeCursor[c]=true;
                }
            }
            for(int axis=0;axis<3;++axis) {
                char label[64];snprintf(label,sizeof(label),"Y%d 幅值游标",axis+1);
                if(ImGui::BeginMenu(label,used[axis])) {
                    for(int c=0;c<2;++c)if(ImGui::MenuItem(c==0?"在此放置幅值游标 A":"在此放置幅值游标 B")) {
                        if(view.cursorAxis!=axis){view.valueCursor[0]=false;view.valueCursor[1]=false;}
                        view.cursorAxis=axis;view.valuePosition[c]=view.menuY[axis];view.valueCursor[c]=true;
                    }
                    ImGui::EndMenu();
                }
            }
            ImGui::Separator();
            if(ImGui::MenuItem("清除时间游标"))view.timeCursor[0]=view.timeCursor[1]=false;
            if(ImGui::MenuItem("清除幅值游标"))view.valueCursor[0]=view.valueCursor[1]=false;
            if(ImGui::MenuItem("清除全部游标")) {
                view.timeCursor[0]=view.timeCursor[1]=false;view.valueCursor[0]=view.valueCursor[1]=false;
            }
            ImGui::Separator();
            if(ImGui::MenuItem("背景设置…"))OpenScopeAppearanceSettings();
            ImGui::EndPopup();
        }
        const ImVec4 cursorColors[2]={appearance.Color(ScopeColor::CursorA),appearance.Color(ScopeColor::CursorB)};
        for(int c=0;c<2;++c) {
            ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);
            if(view.timeCursor[c]) {
                bool held=false;
                ImPlot::DragLineX(100+c,&view.timePosition[c],cursorColors[c],1.5f,ImPlotDragToolFlags_NoFit,nullptr,nullptr,&held);
                if(held)ImPlot::CancelPlotSelection();
                ImPlot::TagX(view.timePosition[c],cursorColors[c],c==0?"tA":"tB");
            }
            if(view.valueCursor[c]) {
                ImPlot::SetAxes(ImAxis_X1,ImAxis(ImAxis_Y1+view.cursorAxis));
                bool held=false;
                ImPlot::DragLineY(200+c,&view.valuePosition[c],cursorColors[c],1.5f,ImPlotDragToolFlags_NoFit,nullptr,nullptr,&held);
                if(held)ImPlot::CancelPlotSelection();
                ImPlot::TagY(view.valuePosition[c],cursorColors[c],c==0?"yA":"yB");
            }
        }
        for(int axis=0;axis<3;++axis)if(used[axis]) {
            const auto limits=ImPlot::GetPlotLimits(ImAxis_X1,ImAxis(ImAxis_Y1+axis));
            const double span=limits.Y.Max-limits.Y.Min;
            if(std::isfinite(span)&&span>0)view.ySpan[axis]=span;
        }
        DrawHoverReadout(data,view,used);
        ImPlot::EndPlot();
    }
    ImPlot::GetInputMap()=savedInput;
    ImPlot::PopStyleColor(8);
    ImGui::PopFont();
    return freezeDisplay;
}
void DrawCursorReadout(const Snapshot& data,const ScopeView& view) {
    if(!view.timeCursor[0]&&!view.timeCursor[1])ImGui::TextDisabled("时间游标：右键波形区放置 A / B");
    else {
        std::string text="时间：";char value[160];
        for(int c=0;c<2;++c)if(view.timeCursor[c]){snprintf(value,sizeof(value),"%s = %.7g s  ",c==0?"A":"B",view.timePosition[c]);text+=value;}
        if(view.timeCursor[0]&&view.timeCursor[1]) {
            const double dt=view.timePosition[1]-view.timePosition[0];
            snprintf(value,sizeof(value),"Δt (B−A) = %.7g s",dt);text+=value;
            if(std::abs(dt)>0 && std::isfinite(1/std::abs(dt))){snprintf(value,sizeof(value),"  1/|Δt| = %.7g Hz",1/std::abs(dt));text+=value;}
            else text+="  1/|Δt| = --";
        }
        ImGui::TextUnformatted(text.c_str());
    }
    if(!view.valueCursor[0]&&!view.valueCursor[1])ImGui::TextDisabled("幅值游标：右键选择 Y1 / Y2 / Y3，在同一纵轴放置 A / B");
    else {
        const std::string unit=AxisUnit(data,view,view.cursorAxis);
        char value[160];snprintf(value,sizeof(value),"幅值 Y%d [%s]：",view.cursorAxis+1,unit.c_str());std::string text=value;
        for(int c=0;c<2;++c)if(view.valueCursor[c]){snprintf(value,sizeof(value),"%s = %.7g  ",c==0?"A":"B",view.valuePosition[c]);text+=value;}
        if(view.valueCursor[0]&&view.valueCursor[1]){snprintf(value,sizeof(value),"ΔY (B−A) = %.7g",view.valuePosition[1]-view.valuePosition[0]);text+=value;}
        ImGui::TextUnformatted(text.c_str());
    }
}
}
void Draw() {
    if(!session)session=std::make_unique<Session>();
    static SerialPortList ports=EnumerateSerialPorts();
    static std::string selected;
    static ConnectionConfig connection;
    static CaptureSelection selection;
    static int divider=10;
    static ScopeView liveView, fileView;
    static bool showSamplePoints=false;
    static std::filesystem::path currentFile;
    static Snapshot fileData;
    static bool initialSetup=true;
    static Snapshot data;
    static Snapshot pausedData;
    static bool paused=false;
    static auto refreshed=std::chrono::steady_clock::time_point{};
    const auto now=std::chrono::steady_clock::now();
    if(now-refreshed>=std::chrono::milliseconds(50)){data=session->Get();refreshed=now;}
    const bool closed=data.state==State::Disconnected||data.state==State::Error;
    const bool active=data.state==State::Sampling||data.state==State::Draining||data.state==State::Starting;
    if(data.state!=State::Sampling)paused=false;
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("ServoTool",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted("ServoTool  /  连续示波器");ImGui::SameLine();
    ImGui::TextColored(active?ImVec4(0.1f,0.55f,0.28f,1):ImVec4(0.4f,0.45f,0.5f,1),"  %s",StateName(data.state));
    ImGui::SameLine();ImGui::BeginDisabled(!closed);ImGui::SetNextItemWidth(120);
    if(ImGui::BeginCombo("##port",selected.empty()?"选择串口":selected.c_str())) {
        for(const auto& p:ports.ports)if(ImGui::Selectable(p.c_str(),selected==p))selected=p;
        ImGui::EndCombo();
    }
    ImGui::SameLine();if(ImGui::Button("刷新"))ports=EnumerateSerialPorts();
    ImGui::SameLine();ImGui::SetNextItemWidth(125);
    bool openSerialSettings=false;
    const std::string baudLabel=std::to_string(connection.baudRate);
    if(ImGui::BeginCombo("bps",baudLabel.c_str())) {
        const int rates[]={9600,19200,38400,57600,115200,230400,250000,460800,500000,921600,1000000,1500000,2000000,3000000};
        for(int rate:rates) {
            const std::string label=std::to_string(rate);
            if(ImGui::Selectable(label.c_str(),connection.baudRate==rate))connection.baudRate=rate;
            if(connection.baudRate==rate)ImGui::SetItemDefaultFocus();
        }
        if(ImGui::Selectable("自定义…"))openSerialSettings=true;
        ImGui::EndCombo();
    }
    ImGui::SameLine();if(ImGui::Button("串口设置"))openSerialSettings=true;
    if(openSerialSettings)ImGui::OpenPopup("serial-settings");
    if(ImGui::BeginPopup("serial-settings")) {
        ImGui::TextUnformatted("连接参数（断开后修改）");
        ImGui::SetNextItemWidth(180);ImGui::InputInt("波特率 / bps",&connection.baudRate,0,0);
        ImGui::SetNextItemWidth(180);ImGui::InputInt("响应余量 / ms",&connection.responseMarginMs,10,100);
        ImGui::SetNextItemWidth(180);ImGui::InputInt("收发间隔 / ms",&connection.turnaroundMs,1,5);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+410);
        ImGui::TextUnformatted("波特率 9600～3000000；响应余量 50～2000 ms；收发间隔 2～100 ms。固定 8N1、无流控、站号 1。");
        if(connection.IsValid()) {
            ImGui::Text("最大 READ 超时 %d ms · 帧间隔 %d ms",connection.ResponseTimeoutMs(8,512),connection.FrameGapMs());
            ImGui::Text("512 字节纯传输约 %.2f ms",512.0*10000/connection.baudRate);
        } else ImGui::TextColored(ImVec4(0.8f,0.2f,0.1f,1),"参数超出范围，修正后才能连接。");
        ImGui::TextWrapped("超时自动包含请求与响应的传输时间、帧间隔及响应余量。波特率必须与下位机一致；不自动修改下位机。不支持的速率会显示驱动错误。");
        ImGui::PopTextWrapPos();
        if(ImGui::Button("恢复默认"))connection=ConnectionConfig{};
        ImGui::SameLine();if(ImGui::Button("关闭"))ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SameLine();ImGui::BeginDisabled(selected.empty()||!connection.IsValid());
    if(ImGui::Button("连接")){session->Connect(selected,connection);data=session->Get();}
    ImGui::EndDisabled();ImGui::EndDisabled();ImGui::SameLine();ImGui::BeginDisabled(closed);
    if(ImGui::Button("断开"))session->Disconnect();
    ImGui::EndDisabled();
    if(closed&&!connection.IsValid())ImGui::TextColored(ImVec4(0.8f,0.2f,0.1f,1),"请在串口设置中修正参数后连接。");
    ImGui::Separator();
    ImGui::BeginDisabled(data.state!=State::Idle || !selection.catalog);
    if(ImGui::Button("开始采集")) {
        CaptureConfig cfg;
        cfg.divider=uint8_t(divider);
        cfg.catalog=selection.catalog;
        cfg.signals.assign(selection.ids.begin(),selection.ids.begin()+selection.count);
        if(session->Start(std::move(cfg))){
            currentFile.clear(); fileNotice.clear(); paused=false;
            liveView.follow=true;liveView.autoY=true;
            liveView.timeCursor[0]=liveView.timeCursor[1]=false;
            liveView.valueCursor[0]=liveView.valueCursor[1]=false;
            data=session->Get();
        }
    }
    ImGui::EndDisabled();
    if(!selection.catalog && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("请先在“采集设置”中加载有效的项目信号配置。");
    ImGui::SameLine();
    ImGui::BeginDisabled(data.state!=State::Sampling||data.points.empty());
    if(ImGui::Button(paused?"继续显示":"暂停显示")) {
        if(paused){paused=false;liveView.follow=true;liveView.autoY=true;}
        else {pausedData=data;paused=true;liveView.follow=false;liveView.autoY=false;}
    }
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("冻结当前画面，后台继续采集。继续显示返回最新记录；停止采集才会停止设备采样并排空。");
    ImGui::SameLine();ImGui::BeginDisabled(!active);
    if(ImGui::Button("停止采集")){paused=false;session->Stop();}
    ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::BeginDisabled(!closed && data.state!=State::Idle);
    bool openedFile=false;
    if(ImGui::Button("打开波形")) {
        openedFile=OpenWaveformDialog(fileData,currentFile);
        if(openedFile) {
            fileView=ScopeView{};
            fileView.follow=false;fileView.autoY=false;
            fileView.ySpan.fill(0);
            fileView.snapHover=liveView.snapHover;
            initialSetup=false;
        }
    }
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("打开设备保存的波形或 UTF-8 数据表（时间列 + 通道列）。采集中请先停止采集。");
    if(!currentFile.empty()) {
        ImGui::SameLine();
        if(ImGui::Button("返回设备波形")) {currentFile.clear();fileNotice.clear();}
    }
    const bool offline=!currentFile.empty();
    const Snapshot& shown=offline?fileData:(paused?pausedData:data);
    ScopeView& view=offline?fileView:liveView;
    ImGui::SameLine();ImGui::BeginDisabled(shown.points.empty());
    if(ImGui::Button("保存波形"))SaveWaveformDialog(shown);
    ImGui::EndDisabled();ImGui::SameLine();
    if(!offline) {ImGui::Checkbox("实时跟随",&view.follow);ImGui::SameLine();}
    ImGui::BeginDisabled(shown.points.empty());
    bool fit=ImGui::Button("波形居中");if(fit){view.follow=false;view.autoY=false;}
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("将可见波形移到纵轴中间，保留当前缩放或适当缩小，不放大微小纹波；时间范围显示全部保留记录。");
    ImGui::SameLine();ImGui::Checkbox("显示采样点",&showSamplePoints);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("在每个有效采样位置显示通道同色圆点。放大波形可分辨相邻采样点。");
    ImGui::SameLine();ImGui::Checkbox("全幅波形",&view.full);
    ImGui::SameLine();
    if(ImGui::RadioButton("选择",!view.panTool))view.panTool=false;
    if(ImGui::IsItemHovered())ImGui::SetTooltip("选择工具。左键拖框，松开后放大选中范围。");
    ImGui::SameLine();
    if(ImGui::RadioButton("手形",view.panTool))view.panTool=true;
    if(ImGui::IsItemHovered())ImGui::SetTooltip("平移工具。按住左键拖动波形，保持当前缩放比例。");
    ImGui::SameLine();if(ImGui::Button("背景设置"))OpenScopeAppearanceSettings();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("设置波形背景、坐标、网格、图例、游标颜色和图表字体。");
    if(ImGui::GetContentRegionAvail().x>250){ImGui::SameLine();ImGui::TextDisabled("%s · 滚轮缩放 · 右键单击游标",view.panTool?"左键平移":"左键框选放大");}

    const float remaining=ImGui::GetContentRegionAvail().y-ImGui::GetTextLineHeightWithSpacing()*2;
    const float footer=ImGui::GetTextLineHeightWithSpacing()*2.5f;
    const float plotHeight=view.full?std::max(160.0f,remaining-footer):std::max(160.0f,(remaining-footer)*0.61f);
    ImGui::PushID(offline?"file-waveform":"device-waveform");
    if(DrawPlot(shown,view,fit||openedFile,plotHeight,showSamplePoints)&&!offline&&!paused&&data.state==State::Sampling) {
        pausedData=data;paused=true;view.follow=false;view.autoY=false;
    }
    ImGui::PopID();
    DrawCursorReadout(shown,view);
    if(!view.full) {
        const float panelHeight=std::max(150.0f,ImGui::GetContentRegionAvail().y-footer);
        ImGui::BeginChild("scope-properties",ImVec2(0,panelHeight),ImGuiChildFlags_Borders);
        if(ImGui::BeginTabBar("scope-settings")) {
            if(ImGui::BeginTabItem("通道显示",nullptr,openedFile?ImGuiTabItemFlags_SetSelected:ImGuiTabItemFlags_None)) {
                ImGui::TextDisabled(offline?"文件波形 · 可选择通道、颜色和纵轴":paused?"暂停画面的通道值 · 后台继续采集":"当前记录 · 显隐和纵轴只影响显示；更换采集信号请打开“采集设置”。");
                if(shown.description.channels.empty())ImGui::TextUnformatted("可打开已有波形，或在采集设置中选择信号并开始采集。");
                else if(ImGui::BeginTable("display-channels",7,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_Resizable|ImGuiTableFlags_ScrollY,ImVec2(0,-1))) {
                    ImGui::TableSetupColumn("显示",ImGuiTableColumnFlags_WidthFixed,45);
                    ImGui::TableSetupColumn("颜色",ImGuiTableColumnFlags_WidthFixed,45);
                    ImGui::TableSetupColumn("通道",ImGuiTableColumnFlags_WidthFixed,50);
                    ImGui::TableSetupColumn("信号",ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("单位",ImGuiTableColumnFlags_WidthFixed,70);
                    ImGui::TableSetupColumn("最新值",ImGuiTableColumnFlags_WidthFixed,120);
                    ImGui::TableSetupColumn("纵轴",ImGuiTableColumnFlags_WidthFixed,100);
                    ImGui::TableSetupScrollFreeze(0,1);ImGui::TableHeadersRow();
                    for(size_t c=0;c<shown.description.channels.size();++c) {
                        ImGui::PushID(int(c));ImGui::TableNextRow();ImGui::TableNextColumn();
                        ImGui::Checkbox("##show",&view.visible[c]);ImGui::TableNextColumn();
                        ImGui::ColorEdit3("##color",&view.colors[c].x,ImGuiColorEditFlags_NoInputs|ImGuiColorEditFlags_NoLabel);
                        ImGui::TableNextColumn();ImGui::Text("CH%zu",c+1);ImGui::TableNextColumn();
                        ImGui::TextUnformatted(shown.ChannelName(c));ImGui::TableNextColumn();
                        ImGui::TextUnformatted(shown.ChannelUnit(c));ImGui::TableNextColumn();
                        if(!shown.points.empty()&&(shown.points.back().valid&(1u<<c)))ImGui::Text("%.7g",shown.points.back().values[c]);
                        else ImGui::TextDisabled("-- 无效");
                        ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);ImGui::Combo("##axis",&view.axes[c],"Y1 左轴\0Y2 右轴\0Y3 右轴\0");
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("采集设置",nullptr,initialSetup?ImGuiTabItemFlags_SetSelected:ImGuiTabItemFlags_None)) {
                initialSetup=false;
                const bool editable=data.state==State::Disconnected || data.state==State::Idle || data.state==State::Error;
                DrawProfileSelector(selection,editable);
                const auto& catalog=selection.catalog;
                int& count=selection.count;
                if(catalog) {
                    ImGui::BeginDisabled(!editable);
                    ImGui::SetNextItemWidth(110);
                    const std::string channelCountLabel=std::to_string(count)+" 路";
                    if(ImGui::BeginCombo("通道数",channelCountLabel.c_str())) {
                        for(int n=1;n<=16;++n) {
                            const std::string label=std::to_string(n)+" 路";
                            if(ImGui::Selectable(label.c_str(),count==n))count=n;
                            if(count==n)ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();ImGui::SetNextItemWidth(160);
                    if(ImGui::InputInt("采样分频",&divider,1,10))divider=std::clamp(divider,1,255);
                    if(ImGui::IsItemHovered())ImGui::SetTooltip("直接输入 1～255，或用 − / + 每次调整 1；按住 Ctrl 点击每次调整 10。下次开始采集时应用。");
                    if(!catalog->presets.empty()) {
                        ImGui::SameLine();ImGui::SetNextItemWidth(170);
                        if(ImGui::BeginCombo("##capture-preset","通道预设")) {
                            for(const auto& preset:catalog->presets) {
                                const bool matches=static_cast<int>(preset.signals.size())==count &&
                                    std::equal(preset.signals.begin(),preset.signals.end(),selection.ids.begin());
                                if(ImGui::Selectable(preset.name.c_str(),matches)) {
                                    std::copy(preset.signals.begin(),preset.signals.end(),selection.ids.begin());
                                    count=static_cast<int>(preset.signals.size());
                                }
                            }
                            ImGui::EndCombo();
                        }
                    }
                    ImGui::EndDisabled();
                    const auto limits = ScopeLimitsForPointBytes(ScopePointBytes(count));
                    const bool hasDeviceTick = !closed && data.description.tickNs != 0;
                    const uint32_t tickNs = hasDeviceTick ? data.description.tickNs : ScopeExampleTickNs;
                    const double intervalMs = double(divider) * tickNs / 1e6;
                    ImGui::Text("名义间隔 %.6g ms · %.1f 点/秒 · %d B/点 · 每包最多 %d 点 · 设备缓存 %d 点",
                        intervalMs, 1000.0 / intervalMs, limits.pointBytes, limits.pointsPerRead, limits.bufferPoints);
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s。设备有 %d B 样本缓存，每个 READ 响应最多 %d B，按完整采样点计算容量。",
                            hasDeviceTick ? "按本次连接最近的设备时基估算" : "按 GD32 例程的 1 ms 时基估算",
                            ScopeSampleBufferBytes, ScopeMaxResponseBytes);
                    }
                    const auto& link=closed?connection:data.connection;
                    if(link.IsValid()) {
                        const double load = limits.WireBytesPerSecond(divider, tickNs) * 10.0 / link.baudRate;
                        ImGui::Text("%d bps · 理论线路占用约 %.1f%%%s",link.baudRate,load*100,
                            load>=1?"（带宽不足，请增大分频或减少通道）":load>=0.7?"（余量较小）":"");
                        if(ImGui::IsItemHovered())ImGui::SetTooltip("按满包估算，含 READ 请求和响应头。例程的判帧静默、485 换向、USB 调度、诊断和重试会占用额外时间。实际积压见“通信与诊断”。");
                    }
                    ImGui::BeginDisabled(!editable);
                    if(ImGui::BeginTable("capture-channels",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY,ImVec2(0,-1))) {
                        ImGui::TableSetupColumn("通道",ImGuiTableColumnFlags_WidthFixed,60);
                        ImGui::TableSetupColumn("采集信号",ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("单位",ImGuiTableColumnFlags_WidthFixed,100);
                        ImGui::TableSetupColumn("数据类型",ImGuiTableColumnFlags_WidthFixed,90);
                        ImGui::TableSetupScrollFreeze(0,1);ImGui::TableHeadersRow();
                        for(int c=0;c<count;++c) {
                            ImGui::PushID(c);ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::Text("CH%d",c+1);
                            ImGui::TableNextColumn();
                            const auto& signal=SignalCombo(*catalog,selection.ids[c]);
                            ImGui::TableNextColumn();ImGui::TextUnformatted(signal.unit.c_str());
                            ImGui::TableNextColumn();ImGui::TextUnformatted(SignalTypeName(signal.encoding));
                            ImGui::PopID();
                        }
                        ImGui::EndTable();
                    }
                    ImGui::EndDisabled();
                } else ImGui::TextDisabled("请选择与下位机项目对应的 JSON 配置文件。");
                ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("时基与显示")) {
                if(ImGui::Button("背景、颜色与字体设置…"))OpenScopeAppearanceSettings();
                ImGui::SetNextItemWidth(200);ImGui::SliderFloat("时间窗口 / s",&view.seconds,1,60,"%.1f",ImGuiSliderFlags_AlwaysClamp);
                ImGui::Checkbox("纵轴自动适配",&view.autoY);
                ImGui::Checkbox("十字线自动吸附采样点",&view.snapHover);
                ImGui::TextWrapped("开启时十字线及提示对齐到鼠标时间附近的可见有效采样点；关闭后跟随鼠标自由移动。隐藏通道和无效点不参与吸附。");
                ImGui::TextWrapped("最新采样为 0 s，过去为负时间。实时跟随按时间窗口滚动；手动缩放或拖动会退出跟随及纵轴自动适配。");
                ImGui::TextWrapped("Y1 / Y2 / Y3 独立缩放，通道可自由分组。同一单位的信号建议放在同一纵轴；不对原值归一化或滤波。暂停跟随不停止采集。");
                ImGui::TextDisabled("当前固件提供连续采样，触发与高速录波尚未开放。");
                ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("通信与诊断")) {
                ImGui::Text("本次/上次连接：%d bps / 8N1 / 站号 1",data.connection.baudRate);
                ImGui::Text("最大 READ 超时 %d ms | 帧间隔 %d ms | 响应余量 %d ms",data.connection.ResponseTimeoutMs(8,512),data.connection.FrameGapMs(),data.connection.responseMarginMs);
                if (!data.description.channels.empty()) {
                    const auto& desc = data.description;
                    const auto limits = ScopeLimitsForPointBytes(desc.pointBytes);
                    ImGui::Text("采集编号 %lu | 时基 %lu ns/tick | 步长 %lu tick | %.6g ms/点",
                        static_cast<unsigned long>(desc.acquisition), static_cast<unsigned long>(desc.tickNs),
                        static_cast<unsigned long>(desc.step), double(desc.step) * desc.tickNs / 1e6);
                    ImGui::Text("设备缓存 %u / %d 点（%.1f%%） | 缓存满丢点 %lu | 时间断点 %llu 处",
                        unsigned(data.buffered), limits.bufferPoints, 100.0 * data.buffered / limits.bufferPoints,
                        static_cast<unsigned long>(data.dropped), static_cast<unsigned long long>(data.gaps));
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("缓存占用来自最近一次状态查询，含已发送但尚未确认的点。\n设备缓存满时累计丢弃的新点数（上限 4294967295）。\n时间断点按设备缺点标志或相邻块的 tick 不连续计数，一处可跨多个点。");
                    ImGui::Text("已接收数据包 %llu | 上个数据包 %u 点 / 单包最多 %d 点 | 重试 %llu 次 | 主机淘汰 %llu 点",
                        static_cast<unsigned long long>(data.dataBlocks), unsigned(data.lastBlockPoints), limits.pointsPerRead,
                        static_cast<unsigned long long>(data.retries), static_cast<unsigned long long>(data.evicted));
                    const double rate = limits.WireBytesPerSecond(desc.step, desc.tickNs);
                    ImGui::Text("理论线路负载 %.0f B/s / 上限 %.0f B/s（按满包估算）",rate,data.connection.baudRate/10.0);
                }
                if(ports.error)ImGui::Text("端口枚举错误 %lu",static_cast<unsigned long>(ports.error));
                ImGui::TextWrapped("停止采集仅停止示波器，不是电机失能。当前未提供电机控制与心跳。");
                ImGui::Separator();for(const auto& log:data.logs)ImGui::TextWrapped("%s",log.c_str());
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
    }
    ImGui::Separator();
    if(offline) {
        ImGui::Text("离线波形 | %zu 通道 | %zu 点 | %s",shown.description.channels.size(),shown.points.size(),currentFile.filename().u8string().c_str());
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",currentFile.u8string().c_str());
    } else {
        ImGui::Text("%s | 接收 %llu 点 | 保留 %zu | 缓存满丢点 %lu | %s",StateName(data.state),static_cast<unsigned long long>(data.received),data.points.size(),static_cast<unsigned long>(data.dropped),paused?"显示已暂停（后台采集中）":view.follow?"实时跟随":"手动视图");
    }
    const char* notice=fileNotice.empty()?(offline?"可在波形上右键放置测量游标":data.message.c_str()):fileNotice.c_str();
    ImGui::TextUnformatted(notice);
    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",notice);
    if(!fileNotice.empty()&&!offline) {ImGui::SameLine();ImGui::TextUnformatted(data.message.c_str());}
    if(!ScopeAppearanceNotice().empty()){ImGui::SameLine();ImGui::TextColored(ImVec4(0.8f,0.15f,0.1f,1),"%s",ScopeAppearanceNotice().c_str());}
    DrawScopeAppearanceSettings();
    ImGui::End();
}
}
