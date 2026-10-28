#include "ui.h"
#include "session.h"
#include "../SerialTool/communication/serial_devices.h"
#include "imgui.h"
#include "implot.h"
#include <commdlg.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <algorithm>

namespace servo_tool {
namespace {
std::unique_ptr<Session> session;
std::string exportResult;
void Export(const Snapshot& data) {
    wchar_t path[32768] = L"servo-scope.csv";
    OPENFILENAMEW dialog{}; dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow(); dialog.lpstrFilter = L"CSV 文件\0*.csv\0\0";
    dialog.lpstrFile = path; dialog.nMaxFile = 32768; dialog.lpstrDefExt = L"csv";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) { if (CommDlgExtendedError()) exportResult = "无法打开保存对话框"; return; }
    std::ofstream output(std::filesystem::path(path),std::ios::binary);
    output << "\xEF\xBB\xBF" << "session,acquisition,tick,time_from_latest_s,gap,valid_mask";
    for (size_t c = 0; c < data.description.channels.size(); ++c) {
        const auto& ch = data.description.channels[c]; const auto* signal = scope::FindSignal(ch.signal);
        output << ",CH" << c+1 << '_' << (signal ? signal->name : "unknown") << '[' << (signal ? signal->unit : "raw") << ']';
    }
    output << '\n' << std::setprecision(17);
    const uint64_t latest = data.points.back().tick;
    for (const auto& point : data.points) {
        output << data.description.session << ',' << data.description.acquisition << ',' << point.tick << ','
            << (point.tick == latest ? 0.0 : -double(latest-point.tick)*data.description.tickNs/1e9) << ',' << point.gap << ',' << point.valid;
        for (size_t c = 0; c < data.description.channels.size(); ++c) {
            output << ','; if (point.valid & (1u << c)) output << point.values[c];
        }
        output << '\n';
    }
    output.flush(); const bool success = output.good(); output.close();
    exportResult = success && !output.fail() ? "已导出当前保留的数据（无效值为空；最新点为 0 s，历史时间为负）" : "导出失败：请检查路径、权限或磁盘空间";
}
}
void Shutdown() { session.reset(); }
namespace {
struct ScopeView {
    bool follow = true, autoY = true, full = false;
    bool snapHover = true;
    float seconds = 10;
    std::array<bool,16> visible;
    std::array<int,16> axes{};
    std::array<double,3> ySpan{{2,2,2}};
    std::array<ImVec4,16> colors;
    bool timeCursor[2]{}, valueCursor[2]{};
    double timePosition[2]{}, valuePosition[2]{};
    int cursorAxis=0;
    double menuX=0,menuY[3]{};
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
void SignalCombo(int& choice) {
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##source",scope::Signals()[choice].name)) {
        for (int i=0;i<int(scope::Signals().size());++i) {
            const auto& signal=scope::Signals()[i]; char label[160];
            snprintf(label,sizeof(label),"%s [%s] · 0x%04X",signal.name,signal.unit,signal.id);
            if (ImGui::Selectable(label,choice==i)) choice=i;
        }
        ImGui::EndCombo();
    }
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
    const ImU32 crossColor=ImGui::ColorConvertFloat4ToU32(snapped?view.colors[nearestChannel]:ImVec4(0.75f,0.8f,0.85f,0.8f));
    ImPlot::GetPlotDrawList()->AddLine(ImVec2(crosshair.x,plotOrigin.y),ImVec2(crosshair.x,plotOrigin.y+plotSize.y),crossColor);
    ImPlot::GetPlotDrawList()->AddLine(ImVec2(plotOrigin.x,crosshair.y),ImVec2(plotOrigin.x+plotSize.x,crosshair.y),crossColor);
    ImPlot::PopPlotClipRect();
    ImGui::BeginTooltip();
    if(!snapped)ImGui::Text("鼠标位置  X = %.7g s",mouse.x);
    if(view.snapHover&&!found)ImGui::TextDisabled("当前位置附近无可见有效采样点，显示自由坐标");
    for(int axis=0;axis<3;++axis)if(!snapped&&used[axis]) {
        std::string unit;
        for(size_t c=0;c<data.description.channels.size();++c)if(view.visible[c]&&view.axes[c]==axis) {
            const auto* signal=scope::FindSignal(data.description.channels[c].signal);
            const std::string current=signal?signal->unit:"raw";
            if(unit.empty())unit=current;else if(unit!=current){unit="混合单位";break;}
        }
        const double value=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis(ImAxis_Y1+axis)).y;
        ImGui::Text("Y%d = %.7g %s",axis+1,value,unit.empty()?"原始值":unit.c_str());
    }
    if(found) {
        const auto& point=data.points[nearestPoint];
        const auto* signal=scope::FindSignal(data.description.channels[nearestChannel].signal);
        if(!snapped)ImGui::Separator();
        ImGui::TextColored(view.colors[nearestChannel],"%s · CH%zu %s · Y%d",snapped?"已吸附采样点":"最近采样点",nearestChannel+1,signal?signal->name:"未知信号",view.axes[nearestChannel]+1);
        ImGui::Text("X = %.7g s",time(point));
        ImGui::Text("Y = %.7g %s",point.values[nearestChannel],signal?signal->unit:"raw");
    }
    ImGui::EndTooltip();
}
bool DrawPlot(const Snapshot& data,ScopeView& view,bool fit,float height) {
    bool freezeDisplay=false;
    const auto& desc=data.description;
    std::vector<double> x; std::array<std::vector<double>,16> y;
    const double nan=std::numeric_limits<double>::quiet_NaN();
    const uint64_t latest=data.points.empty()?0:data.points.back().tick;
    for (const auto& point:data.points) {
        const double t=point.tick==latest?0.0:-double(latest-point.tick)*desc.tickNs/1e9;
        if (point.gap) {x.push_back(t);for(size_t c=0;c<desc.channels.size();++c)y[c].push_back(nan);}
        x.push_back(t);for(size_t c=0;c<desc.channels.size();++c)y[c].push_back(point.values[c]);
    }
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x,height);
    const bool over=ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(origin,ImVec2(origin.x+size.x,origin.y+size.y));
    if (over && (ImGui::GetIO().MouseWheel!=0 || ImGui::GetIO().MouseWheelH!=0 ||
        ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2))) {
        view.follow=false;view.autoY=false;
    }
    ImPlot::PushStyleColor(ImPlotCol_FrameBg,ImVec4(0.06f,0.07f,0.09f,1));
    ImPlot::PushStyleColor(ImPlotCol_PlotBg,ImVec4(0.015f,0.02f,0.025f,1));
    ImPlot::PushStyleColor(ImPlotCol_AxisText,ImVec4(0.8f,0.83f,0.88f,1));
    ImPlot::PushStyleColor(ImPlotCol_AxisGrid,ImVec4(0.22f,0.25f,0.28f,1));
    ImPlot::PushStyleColor(ImPlotCol_LegendBg,ImVec4(0.08f,0.09f,0.12f,0.94f));
    ImPlot::PushStyleColor(ImPlotCol_LegendText,ImVec4(0.9f,0.92f,0.95f,1));
    ImPlot::PushStyleColor(ImPlotCol_InlayText,ImVec4(0.8f,0.83f,0.88f,1));
    ImPlot::PushStyleColor(ImPlotCol_Crosshairs,ImVec4(0.75f,0.8f,0.85f,0.8f));
    // Reserve RMB for cursor placement; box selection remains available on MMB.
    const auto savedInput=ImPlot::GetInputMap();
    ImPlot::GetInputMap().Select=ImGuiMouseButton_Middle;
    if (ImPlot::BeginPlot("##scope",ImVec2(-1,height),ImPlotFlags_NoMenus|ImPlotFlags_NoMouseText)) {
        const auto yFlags=view.autoY&&!data.points.empty()?ImPlotAxisFlags_AutoFit:ImPlotAxisFlags_None;
        ImPlot::SetupAxes("相对最新采样 / s（最新 = 0）","Y1",0,yFlags);
        bool used[3]={true,false,false};
        for(size_t c=0;c<desc.channels.size();++c) if(view.visible[c])used[view.axes[c]]=true;
        if(view.valueCursor[0]||view.valueCursor[1])used[view.cursorAxis]=true;
        if(used[1])ImPlot::SetupAxis(ImAxis_Y2,"Y2",yFlags|ImPlotAxisFlags_Opposite);
        if(used[2])ImPlot::SetupAxis(ImAxis_Y3,"Y3",yFlags|ImPlotAxisFlags_Opposite);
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
            const auto* signal=scope::FindSignal(desc.channels[c].signal);char label[160];
            snprintf(label,sizeof(label),"CH%zu %s [%s] · Y%d",c+1,signal?signal->name:"未知",signal?signal->unit:"raw",view.axes[c]+1);
            ImPlotSpec style;style.LineColor=view.colors[c];style.LineWeight=1.5f;
            ImPlot::PlotLine(label,x.data(),y[c].data(),int(x.size()),style);
        }
        if(data.points.empty())ImPlot::PlotText("选择通道后开始采集",-view.seconds*0.5,0);
        ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);
        if(ImPlot::IsPlotHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            view.menuX=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis_Y1).x;
            for(int axis=0;axis<3;++axis)if(used[axis])view.menuY[axis]=ImPlot::GetPlotMousePos(ImAxis_X1,ImAxis(ImAxis_Y1+axis)).y;
            ImGui::OpenPopup("measurement-cursors");freezeDisplay=true;
        }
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
            ImGui::EndPopup();
        }
        const ImVec4 cursorColors[2]={ImVec4(1,0.85f,0.2f,1),ImVec4(0.2f,0.85f,1,1)};
        for(int c=0;c<2;++c) {
            ImPlot::SetAxes(ImAxis_X1,ImAxis_Y1);
            if(view.timeCursor[c]) {
                ImPlot::DragLineX(100+c,&view.timePosition[c],cursorColors[c],1.5f,ImPlotDragToolFlags_NoFit);
                ImPlot::TagX(view.timePosition[c],cursorColors[c],c==0?"tA":"tB");
            }
            if(view.valueCursor[c]) {
                ImPlot::SetAxes(ImAxis_X1,ImAxis(ImAxis_Y1+view.cursorAxis));
                ImPlot::DragLineY(200+c,&view.valuePosition[c],cursorColors[c],1.5f,ImPlotDragToolFlags_NoFit);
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
        std::string unit;
        for(size_t c=0;c<data.description.channels.size();++c)if(view.visible[c]&&view.axes[c]==view.cursorAxis) {
            const auto* signal=scope::FindSignal(data.description.channels[c].signal);
            const std::string current=signal?signal->unit:"raw";
            if(unit.empty())unit=current;else if(unit!=current){unit="混合单位 / 原始值";break;}
        }
        if(unit.empty())unit="原始值";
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
    static int count=4,divider=10;
    static int choices[16]={0,1,2,7};
    static ScopeView view;
    static bool initialSetup=true;
    static Snapshot data;
    static Snapshot pausedData;
    static bool paused=false;
    static auto refreshed=std::chrono::steady_clock::time_point{};
    const auto now=std::chrono::steady_clock::now();
    if(now-refreshed>=std::chrono::milliseconds(50)){data=session->Get();refreshed=now;}
    const bool closed=data.state==State::Disconnected||data.state==State::Error;
    const bool active=data.state==State::Sampling||data.state==State::Draining||data.state==State::Starting;
    const bool editable=closed||data.state==State::Idle;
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
    ImGui::SameLine();ImGui::BeginDisabled(selected.empty());
    if(ImGui::Button("连接"))session->Connect(selected);
    ImGui::EndDisabled();ImGui::EndDisabled();ImGui::SameLine();ImGui::BeginDisabled(closed);
    if(ImGui::Button("断开"))session->Disconnect();
    ImGui::EndDisabled();
    ImGui::Separator();
    ImGui::BeginDisabled(data.state!=State::Idle);
    if(ImGui::Button("开始采集")) {
        CaptureConfig cfg;cfg.divider=uint8_t(divider);cfg.signals.clear();
        for(int c=0;c<count;++c)cfg.signals.push_back(scope::Signals()[choices[c]].id);
        if(session->Start(std::move(cfg))){paused=false;view.follow=true;view.autoY=true;view.timeCursor[0]=view.timeCursor[1]=false;view.valueCursor[0]=view.valueCursor[1]=false;data=session->Get();}
    }
    ImGui::EndDisabled();ImGui::SameLine();
    ImGui::BeginDisabled(data.state!=State::Sampling||data.points.empty());
    if(ImGui::Button(paused?"继续显示":"暂停显示")) {
        if(paused){paused=false;view.follow=true;view.autoY=true;}
        else {pausedData=data;paused=true;view.follow=false;view.autoY=false;}
    }
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("冻结当前画面，后台继续采集。继续显示返回最新记录；停止采集才会停止设备采样并排空。");
    ImGui::SameLine();ImGui::BeginDisabled(!active);
    if(ImGui::Button("停止采集")){paused=false;session->Stop();}
    ImGui::EndDisabled();
    // The frozen snapshot also supplies the channel values and CSV so they agree
    // with the displayed curve. Connection status/diagnostics stay live.
    const Snapshot& shown=paused?pausedData:data;
    ImGui::SameLine();ImGui::BeginDisabled(shown.points.empty());
    if(ImGui::Button("导出 CSV"))Export(shown);
    ImGui::EndDisabled();ImGui::SameLine();
    ImGui::Checkbox("实时跟随",&view.follow);ImGui::SameLine();
    ImGui::BeginDisabled(shown.points.empty());
    bool fit=ImGui::Button("波形居中");if(fit){view.follow=false;view.autoY=false;}
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered())ImGui::SetTooltip("将可见波形移到纵轴中间，保留当前缩放或适当缩小，不放大微小纹波；时间范围显示全部保留记录。");
    ImGui::SameLine();ImGui::Checkbox("全幅波形",&view.full);
    if(ImGui::GetContentRegionAvail().x>250){ImGui::SameLine();ImGui::TextDisabled("滚轮缩放 · 中键框选 · 右键游标");}

    const float remaining=ImGui::GetContentRegionAvail().y-ImGui::GetTextLineHeightWithSpacing()*2;
    const float footer=ImGui::GetTextLineHeightWithSpacing()*2.5f;
    const float plotHeight=view.full?std::max(160.0f,remaining-footer):std::max(160.0f,(remaining-footer)*0.61f);
    if(DrawPlot(shown,view,fit,plotHeight)&&!paused&&data.state==State::Sampling) {
        pausedData=data;paused=true;view.follow=false;view.autoY=false;
    }
    DrawCursorReadout(shown,view);
    if(!view.full) {
        const float panelHeight=std::max(150.0f,ImGui::GetContentRegionAvail().y-footer);
        ImGui::BeginChild("scope-properties",ImVec2(0,panelHeight),ImGuiChildFlags_Borders);
        if(ImGui::BeginTabBar("scope-settings")) {
            if(ImGui::BeginTabItem("通道显示")) {
                ImGui::TextDisabled(paused?"暂停画面的通道值 · 后台继续采集":"当前记录 · 显隐和纵轴只影响显示；更换采集信号请打开“采集设置”。");
                if(shown.description.channels.empty())ImGui::TextUnformatted("尚无记录，请在采集设置中选择信号并开始采集。");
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
                        const auto* signal=scope::FindSignal(shown.description.channels[c].signal);
                        ImGui::TextUnformatted(signal?signal->name:"未知信号");ImGui::TableNextColumn();
                        ImGui::TextUnformatted(signal?signal->unit:"raw");ImGui::TableNextColumn();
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
                ImGui::SameLine();if(ImGui::Button("速度指令 / 反馈")){count=2;choices[0]=9;choices[1]=8;}
                ImGui::SameLine();if(ImGui::Button("三相电流 / 母线")){count=4;choices[0]=0;choices[1]=1;choices[2]=2;choices[3]=7;}
                ImGui::Text("连续模式 · 名义间隔 %d ms · %.1f 点/秒 · 下次开始采集时应用",divider,1000.0/divider);
                if(ImGui::BeginTable("capture-channels",3,ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY,ImVec2(0,-1))) {
                    ImGui::TableSetupColumn("通道",ImGuiTableColumnFlags_WidthFixed,60);
                    ImGui::TableSetupColumn("采集信号",ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("单位",ImGuiTableColumnFlags_WidthFixed,100);
                    ImGui::TableSetupScrollFreeze(0,1);ImGui::TableHeadersRow();
                    for(int c=0;c<count;++c){ImGui::PushID(c);ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::Text("CH%d",c+1);ImGui::TableNextColumn();SignalCombo(choices[c]);ImGui::TableNextColumn();ImGui::TextUnformatted(scope::Signals()[choices[c]].unit);ImGui::PopID();}
                    ImGui::EndTable();
                }
                ImGui::EndDisabled();ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("时基与显示")) {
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
                ImGui::Text("115200 / 8N1 / 站号 1 | 设备缓存 %u | 断点 %llu | 重试 %llu",data.buffered,static_cast<unsigned long long>(data.gaps),static_cast<unsigned long long>(data.retries));
                ImGui::Text("主机淘汰 %llu 点 | 采集编号 %lu | 实际步长 %lu tick",static_cast<unsigned long long>(data.evicted),static_cast<unsigned long>(data.description.acquisition),static_cast<unsigned long>(data.description.step));
                const double rate=((count+3)/4+4*count)*1000.0/divider;
                ImGui::Text("配置样本负载 %.0f B/s%s",rate,rate>8000?"；带宽余量较小，建议增大分频":"");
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
    ImGui::Text("%s | 接收 %llu 点 | 保留 %zu | 设备丢点 %lu | %s",StateName(data.state),static_cast<unsigned long long>(data.received),data.points.size(),static_cast<unsigned long>(data.dropped),paused?"显示已暂停（后台采集中）":view.follow?"实时跟随":"手动视图");
    ImGui::TextUnformatted(data.message.c_str());
    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",data.message.c_str());
    if(!exportResult.empty()){ImGui::SameLine();ImGui::TextUnformatted(exportResult.c_str());}
    ImGui::End();
}
}
