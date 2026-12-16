"""用四个 Windows 实例核对受限直连、逐条偏好、必经规则和撤销转发授权。"""
import argparse
import json
import tempfile
from pathlib import Path

from windows_e2e import Node, eventually, pair


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable",type=Path)
    parser.add_argument("--report",type=Path)
    args=parser.parse_args()
    rows=[]
    with tempfile.TemporaryDirectory(prefix="LinkDesk-routes-") as temp:
        nodes=[]
        try:
            for name in "ABCD":
                nodes.append(Node(str(args.executable.resolve()),Path(temp),name))
            a,b,c,d=nodes
            for left,right in ((a,b),(b,c),(a,d),(d,c),(a,c)):
                pair(left,right)
            grant=[{"from":a.identity,"to":c.identity}]
            for relay in (b,d):
                relay.command("saveLocal",relay=True,forwardAllow=grant)
            b.configure(c,sendRateKiB=128)
            a.configure(c,sendRateKiB=256)

            def sync(n):
                a.command("probe")
                eventually("signed topology",lambda:f"{n} 台已确认" in a.state()["probeStatus"],45)

            def check(label,via):
                msg=a.send([c],label)
                receipt=a.delivered(msg,c,45)
                path=[a.identity,*(p.identity for p in via),c.identity]
                assert receipt["path"]==path and c.message(msg)["text"]==label,receipt
                rows.append(dict(scenario=label,path=path,receipt=receipt["code"]))

            sync(4)
            check("无限制中继优先于受限直连",[d])
            a.command("saveRoute",id=c.identity,preferred=[[b.identity],[d.identity]],required=[])
            check("首选受限中继优先于无限制候选",[b])
            b.command("saveLocal", relay=True, forwardAny=True, forwardAllow=[])
            sync(4)
            check("允许任意转发时无需定向授权", [b])
            b.stop(crash=True)
            d.configure(c,sendRateKiB=128)
            a.configure(c,sendRateKiB=0)
            sync(3)
            check("第二偏好优先于无限制直连",[d])
            a.command("saveRoute",id=c.identity,preferred=[],required=[b.identity])
            held=a.send([c],"仅经 B")
            eventually("must wait for B",lambda:bool(a.delivery(held,c).get("detail")))
            assert not c.message(held)
            a.command("saveRoute",id=c.identity,preferred=[],required=[],directOnly=True)
            assert a.delivered(held,c)["path"]==[a.identity,c.identity]
            rows.append(dict(scenario="必经设备离线后等待，撤销规则后原任务直连",message=held))
            a.command("saveRoute",id=c.identity,preferred=[[d.identity]],required=[])
            d.command("saveLocal",relay=True,forwardAllow=[])
            sync(3)
            check("撤销中继许可后使用合法直连",[])
        finally:
            for n in reversed(nodes):
                n.stop()
    if args.report:
        args.report.write_text(json.dumps(rows,ensure_ascii=False,indent=2),encoding="utf-8")
    print(json.dumps(rows,ensure_ascii=False))


if __name__=="__main__":
    main()
