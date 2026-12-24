# SPDX-License-Identifier: GPL-3.0-only
"""Race cues at the mixer's own rate, plus the PC cues that were missing.

FIFO A mixes at 8192 Hz and used to pick one sample in 2.7 from the 22050 Hz
clips. Filtering them here removes that aliasing and more than halves their
size. Menu clicks, the opening and the engines keep their original rate."""
import struct
import wave

import numpy as np

from opening_assets import adjust,sample

RATE,PERIOD=8192,2048
IMPACT,TURBO,ENGINE,RED_BEEP,CRUSH=6,11,22,44,51
# A clip can also start before the mixer does, straight from DMA. Eight
# LCD refreshes at 8192 Hz need this much silence after the last sample.
TAIL=1152


def reduced(raw,hz):
    from build_cd import resample
    if hz==RATE: return np.frombuffer(raw,"i1").astype("f")
    x=np.frombuffer(raw,"i1").astype("f")
    # Zeros on both sides keep the filter from smearing the attack.
    pad=np.zeros(64,"f")
    y=resample(np.concatenate((pad,x,pad)),hz)
    skip=round(64*RATE/hz)
    return y[skip:skip+int(np.ceil(len(x)*RATE/hz))]


def quantized(x):
    return np.clip(np.rint(x),-127,127).astype("i1").tobytes()


def wav(path):
    with wave.open(str(path),"rb") as file:
        return sample(path),file.getframerate()


def race_cues(work,root,voices,audio):
    directory=work/"sounds.bin"
    bank=work/"wave_bank.bin"
    entries=list(struct.iter_unpack("<III",directory.read_bytes()))
    pcm=bank.read_bytes()
    if len(entries)!=CRUSH+1: raise ValueError("Unexpected PC sound table")
    general=root/"GENERAL/SOUND"
    # PC control.c adds BOOST/00 at 0xa000 under each car's own horn.
    rush,hz=wav(general/"Boost/00_boost.wav")
    rush=np.frombuffer(rush,"i1").astype("f")
    rush=.625*reduced(np.rint(rush-rush.mean()).clip(-128,127).astype("i1").tobytes(),hz)
    clips=[]
    for i,(start,size,period) in enumerate(entries):
        raw=pcm[start:start+size]
        hz=16777216/period
        if IMPACT<=i<ENGINE or i>=RED_BEEP:
            x=reduced(raw,hz)
            if TURBO<=i<ENGINE:
                # Same scale factor as adjust() used for this horn.
                file=next((general/"Boost").glob(f"{i-TURBO+4:02}_*"))
                a=np.frombuffer(sample(file),"i1").astype("f")
                a-=a.mean()
                k=78/max(1,a.max(),-a.min())
                y=np.zeros(max(len(x),len(rush)),"f")
                y[:len(x)]=x
                y[:len(rush)]+=rush*k
                x=y
            clips.append((quantized(x),PERIOD,bytes(TAIL)))
        else: clips.append((raw,period,None))
    # Appended after CRUSH, in the order of the enum in audio.h.
    raw,hz=wav(general/"COLL/07_omos.wav")
    clips.append((quantized(reduced(adjust(raw,78),hz)),PERIOD,bytes(TAIL)))
    raw,hz=wav(next((general/"Div").glob("03_*")))
    x=reduced(adjust(raw,78),hz)[:RATE*5//4]
    x[-RATE//4:]*=np.linspace(1,0,RATE//4)
    clips.append((quantized(x),PERIOD,bytes(TAIL)))
    raw,hz=wav(next((general/"Boost").glob("01_*")))
    x=reduced(adjust(raw,78),hz)[:RATE*5//6]
    x[-RATE//8:]*=np.linspace(1,0,RATE//8)
    clips.append((quantized(x),PERIOD,bytes(TAIL)))
    thunder=next((root/"LEVELS/Canada/Sound").glob("01_*"))
    hz,=struct.unpack_from("<H",thunder.read_bytes(),0x103)
    clips.append((quantized(reduced(adjust(sample(thunder),78),hz)),PERIOD,bytes(TAIL)))
    # Keep the loop tails of the engines and the opening's DMA padding:
    # everything up to the next clip that was stored after them.
    ends=sorted({a for a,_,_ in entries}|{len(pcm)})
    result,table=bytearray(),bytearray()
    for (raw,period,tail),entry in zip(clips,entries+[None]*4):
        if tail is None:
            tail=b"" if not raw else pcm[entry[0]+len(raw):next(e for e in ends if e>entry[0])]
        result.extend(bytes(-len(result)%4))
        table.extend(struct.pack("<III",len(result),len(raw),period))
        result.extend(raw+tail)
    directory.write_bytes(table)
    bank.write_bytes(result)
    # The rain loop is a scenery voice outside every circuit's range. PC
    # fx.c sets its volume from the number of drops, without distance.
    raw,hz=wav(root/"LEVELS/Canada/Sound/00_rain.wav")
    from build_cd import resample
    x=np.frombuffer(raw,"i1").astype("f")
    y=resample(np.concatenate((x[-256:],x,x[:256])),hz)
    skip=round(256*RATE/hz)
    y=y[skip:skip+int(len(x)*RATE/hz)]
    y-=y.mean()
    y=np.clip(y*85/max(1,np.percentile(abs(y),99.8)),-96,96)
    rain=len(voices)//16
    voices=bytes(voices)+struct.pack("<II4H",len(audio),len(y),0,1,0,0)
    audio=bytes(audio)+quantized(y)
    print("Race cues",len(pcm),"->",len(result),"rain",len(y))
    return voices,audio,rain
