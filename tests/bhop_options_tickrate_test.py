from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[1] / "src/kz"


class BhopOptionsTickrateTest(unittest.TestCase):
    def test_bhop_lists_only_the_two_rates_and_reads_the_applied_mode(self):
        source = (SOURCE / "misc/prefs/misc_prefs.cpp").read_text()
        choices = source.split("void ModeGetChoices(", 1)[1].split("i64 ModeGetCurrent(", 1)[0]
        self.assertIn("KZ::bhop::Enabled()", choices)
        self.assertLess(choices.index("for (const int rate : {100, 128})"), choices.index("FOR_EACH_VEC(modeInfos"))
        self.assertIn("KZ::bhop::ModeForTickrate(rate)", choices)
        current = source.split("i64 ModeGetCurrent(", 1)[1].split("void ModeOnPick(", 1)[0]
        self.assertIn("return KZ::bhop::PlayerTickrate(player);", current)

    def test_options_uses_bhop_transition_and_defers_active_runs_to_confirmation(self):
        prefs = (SOURCE / "misc/prefs/misc_prefs.cpp").read_text()
        picker = prefs.split("void ModeOnPick(", 1)[1].split("void StylesGetChoices(", 1)[0]
        self.assertLess(picker.index("KZ::bhop::SelectOptionsTickrate("), picker.index("g_pKZModeManager->SwitchToMode("))

        source = (SOURCE / "mode/kz_bhop.cpp").read_text()
        options = source.split("void KZ::bhop::SelectOptionsTickrate(", 1)[1].split("SCMD(kz_bhopdiag", 1)[0]
        self.assertLess(options.index("GetTimerRunning()"), options.index("ChangeTickrate(player, rate)"))
        self.assertLess(options.index("CloseLayoutMenu()"), options.index("OpenTickrateMenu(player)"))
        command = options.split("SCMD(kz_tickrate,", 1)[1]
        self.assertIn("OpenTickrateMenu(", command)


if __name__ == "__main__":
    unittest.main()
