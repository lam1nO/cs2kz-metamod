from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[1] / 'src/kz/hud/layout'


class MovementMenuCaptureTest(unittest.TestCase):
    def test_scoped_capture_and_native_windows_release_other_modal_first(self):
        quick = (SOURCE / 'quickmenu.cpp').read_text().split('void KZ::quickmenu::Open(', 1)[1]
        quick = quick.split('void KZ::quickmenu::Close(', 1)[0]
        self.assertLess(quick.index('YieldScopedCapture(player)'), quick.index('SetMode(player, *s, Mode::Drawer)'))
        replay = (SOURCE / 'rpmenu.cpp').read_text().split('void KZHUDService::SetReplayMouse(', 1)[1]
        replay = replay.split('void KZHUDService::RefreshReplayTips(', 1)[0]
        self.assertLess(replay.index('YieldScopedCapture(this->player)'), replay.index('SetInputCaptureEnabled'))
        external = (SOURCE / 'gsmenu.cpp').read_text().split('CON_COMMAND_F(cyb_ui_capture,', 1)[1]
        self.assertLess(external.index('YieldReplayMouse()'), external.index('SetInputCaptureEnabled(player->GetPlayerSlot(), on)'))

    def test_native_clicks_after_scoped_capture_release_are_ignored(self):
        bridge = (SOURCE / 'gsmenu.cpp').read_text()
        self.assertGreaterEqual(bridge.find('if (!e.capture && !e.clickEpoch.empty())'), 0)

    def test_native_modal_also_releases_unscoped_gg1_after_opt_in(self):
        bridge = (SOURCE / 'gsmenu.cpp').read_text()
        handoff = bridge.split('void KZ::gsmenu::YieldScopedCapture(', 1)[1].split('static void CloseForExt(', 1)[0]
        self.assertTrue('KZ::option::UsesUnifiedMovementMenu()' in handoff)
        self.assertTrue('YieldExtGrid(player, true)' in handoff)


if __name__ == '__main__':
    unittest.main()
