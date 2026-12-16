import json
import subprocess
import sys
import unittest

BIN=sys.argv.pop(1)
class Review(unittest.TestCase):
    def runlog(self,log,*args):
        p=subprocess.run([BIN,"can0",*args],input=log,text=True,capture_output=True)
        return p,[json.loads(row) for row in p.stdout.splitlines()]
    def test_reference(self):
        p,r=self.runlog("(1.0) can0 796#022101\n(1.1) can0 797#036101AB\n")
        self.assertEqual(p.returncode,0)
        self.assertEqual(r[0]["data_hex"],"AB")
        self.assertEqual(r[0]["reference_module"],"instruments")
        self.assertFalse(r[0]["vehicle_verified"])
    def test_segmented(self):
        p,r=self.runlog("(1.0) can0 791#0322A123\n(1.1) can0 4F1#100962A123010203\n(1.2) can0 791#300000\n(1.3) can0 4F1#21040506\n")
        self.assertEqual(p.returncode,0)
        self.assertEqual(r[0]["data_hex"],"010203040506")
    def test_wrong_and_writes_ignored(self):
        for log in ["(1.0) can0 796#032E0102\n(1.1) can0 797#036101AB\n",
                    "(1.0) can0 796#022101\n(1.1) can0 797#036102AB\n",
                    "(1.0) can0 796#022101\n(4.0) can0 797#036101AB\n",
                    "(1.0) can0 796#022101\n(1.1) can1 797#036101AB\n",
                    "(1.0) can0 796#022101\n(1.1) can0 797#037F2131\n",
                    "(1.0) can0 791#0322A123\n(1.1) can0 4F1#100962A123010203\n(1.3) can0 4F1#22040506\n"]:
            p,r=self.runlog(log);self.assertEqual(r,[]);self.assertEqual(p.returncode,0)
    def test_pending(self):
        p,r=self.runlog("(1.0) can0 796#022101\n(1.1) can0 797#037F2178\n(1.2) can0 797#036101AB\n")
        self.assertEqual(len(r),1)
    def test_manual_unknown_route(self):
        log="(1.0) can0 601#022123\n(1.1) can0 602#03612301\n"
        self.assertEqual(self.runlog(log)[1],[])
        p,r=self.runlog(log,"601","602")
        self.assertEqual(r[0]["reference_module"],"PTS906_manual_candidate")
        self.assertTrue(r[0]["candidate"])
        self.assertNotEqual(self.runlog(log,"796","602")[0].returncode,0)
    def test_malformed_breaks_pair(self):
        p,r=self.runlog("(1.0) can0 796#022101\ninvalid\n(1.1) can0 797#036101AB\n")
        self.assertEqual(r,[]);self.assertEqual(p.returncode,2)
if __name__=="__main__":unittest.main()
