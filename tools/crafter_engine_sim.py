#!/usr/bin/env python3
"""Deterministic, offline BA/5176 engine-reply simulator. No adapter or vehicle I/O."""
import argparse
import json

from crafter_dpf_group import REPLY_LAYOUT, ENGINE_RPM, INJECTION_REQUEST, ECU_FUEL, decode_response, raw_interval


def encode(field, raw):
    if not isinstance(raw, int) or not 0 <= raw <= 32767:
        raise ValueError("nonnegative signed-16-bit internal raw value required")
    return min(255, raw * field.multiplier // 10000 + field.offset)


def simulate(group, rpm, injection_cmg, fuel_clph):
    """Populate only known fields. Other fields contain synthetic zero codes."""
    codes = {1: {1: encode(ENGINE_RPM, rpm), 2: encode(INJECTION_REQUEST, injection_cmg)},
             15: {1: encode(ENGINE_RPM, rpm), 3: encode(ECU_FUEL, fuel_clph)}}
    if group not in codes:
        raise ValueError("simulator supports groups 1 and 15 only")
    body = bytearray((0x61,group))
    for pos, signature in enumerate(REPLY_LAYOUT[group],1):
        body.extend((0x25,0,0) if signature is None else (*signature,codes[group].get(pos,0)))
    return bytes(body)


def elm_format(payload):
    if len(payload)!=26:
        raise ValueError("expected 26-byte synthetic reply")
    parts = (payload[:6],payload[6:13],payload[13:20],payload[20:])
    return "01A\n" + "\n".join(f"{i}: {p.hex(' ').upper()}" for i,p in enumerate(parts))


def same_source_fuel_check(diag_code, can_word):
    """Static consistency of two encodings, assuming the same ECU raw sample.
    A matching pair is not an independent measurement of physical fuel flow."""
    if not isinstance(diag_code,int) or not isinstance(can_word,int) or not 0 <= diag_code <= 255 or not 0 <= can_word <= 65535:
        raise ValueError("invalid wire code")
    if diag_code==255 or can_word>=65534:
        return {"status":"unavailable_clipped","same_raw_compatible":None}
    raw=(can_word*217+693)//694
    if raw*694//217!=can_word:
        return {"status":"invalid_can_word","same_raw_compatible":None}
    lo,hi=raw_interval(ECU_FUEL,diag_code)
    return {"status":"compared_same_source_only","same_raw_compatible":lo<=raw<=hi,
            "can_raw":raw,"diagnostic_raw_interval":[lo,hi]}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rpm",type=int,required=True)
    parser.add_argument("--injection-cmg",type=int,required=True,help="synthetic requested centi-mg/cycle")
    parser.add_argument("--fuel-clph",type=int,required=True,help="synthetic ECU centi-L/h, independent input")
    args=parser.parse_args()
    try:
        replies={g:simulate(g,args.rpm,args.injection_cmg,args.fuel_clph) for g in (1,15)}
        result={"synthetic":True,"vehicle_validated":False,"replies":{
            str(g):{"request":f"21{g:02X}","elm":elm_format(p),
                    "decoded":decode_response(bytes((0x21,g)),p)} for g,p in replies.items()}}
        result["fuel_encoding_consistency"]=same_source_fuel_check(replies[15][10],
                                                    min(65534,args.fuel_clph*694//217))
        print(json.dumps(result,indent=2,allow_nan=False))
        return 0
    except ValueError as exc:
        parser.error(str(exc))


if __name__=="__main__":
    raise SystemExit(main())
