#include <kt_overlay/overlay.hpp>
#include <ktui/binding/binding.hpp>
#include <ktui/widgets/widgets.hpp>

namespace {

ktui::Property<bool> g_show_reticle{true};
ktui::Property<int>  g_clicks{0};
ktui::Property<std::string> g_status{"按 INSERT 显示/隐藏"};

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        kt::overlay::Config cfg;
        cfg.toggle_key = VK_INSERT;
        cfg.on_init = [](ktui::DxOverlayHost&, kt::overlay::GraphicsApi api) {
            char buf[64]{};
            std::snprintf(buf, sizeof(buf), "已挂载 DX%d · 按 INSERT 显隐", static_cast<int>(api));
            g_status.set(buf);

            kt::overlay::set_ui(ktui::Box {
                .padding = ktui::EdgeInsets(16.0f),
                .child = ktui::Box {
                    .width = 240.0f,
                    .background_color = ktui::Color{0.08f, 0.10f, 0.14f, 0.78f},
                    .border_color = ktui::Color{1.0f, 1.0f, 1.0f, 0.18f},
                    .border_width = 1.0f,
                    .corner_radius = 8.0f,
                    .padding = ktui::EdgeInsets(14.0f),
                    .child = ktui::VStack {
                        .spacing = 8.0f,
                        .children = {
                            ktui::Text { .text = "KerneTile Overlay", .font_size = 15.0f, .font_weight = ktui::FontWeight::SemiBold },
                            ktui::Text { .font_size = 11.5f, .color = ktui::Color{0.65f, 0.85f, 1.0f, 1.0f} }
                                .bind(&ktui::RenderText::set_text, g_status),
                            ktui::ToggleSwitch { .label = "中心准星 (DrawList)" }.bind_two_way(g_show_reticle),
                            ktui::Button {
                                .text = "点击测试",
                                .variant = ktui::ButtonVariant::Accent,
                                .on_click = []() {
                                    g_clicks.set(g_clicks.get() + 1);
                                    g_status.set("已点击 " + std::to_string(g_clicks.get()) + " 次");
                                }
                            }
                        }
                    }
                }
            });
        };
        cfg.on_frame = [](ktui::DxOverlayHost& host, kt::overlay::GraphicsApi) {
            if (!g_show_reticle.get()) return;
            auto* win = host.window();
            if (!win) return;
            const ktui::Vec2 sz = win->size();
            const float cx = sz.x * 0.5f;
            const float cy = sz.y * 0.5f;

            // 即时模式 2D 画笔：每帧在底层绘制准星与文字（对标 ImGui::GetBackgroundDrawList）
            auto& dl = kt::overlay::background_draw_list();
            dl.add_circle(cx, cy, 14.0f, ktui::Color{0.25f, 0.90f, 1.0f, 0.75f}, 1.5f);
            dl.add_line(cx - 8.0f, cy, cx + 8.0f, cy, ktui::Color{0.25f, 0.90f, 1.0f, 0.95f}, 1.5f);
            dl.add_line(cx, cy - 8.0f, cx, cy + 8.0f, ktui::Color{0.25f, 0.90f, 1.0f, 0.95f}, 1.5f);
        };
        kt::overlay::start(hModule, cfg);
    } else if (reason == DLL_PROCESS_DETACH && lpvReserved == nullptr) {
        kt::overlay::stop();
    }
    return TRUE;
}
