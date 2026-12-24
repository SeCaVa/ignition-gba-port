"""Speed, lane and turbo of the computer drivers, sampled from the PC race.

pc_pace.npz holds medians per line node, measured by running the C
reconstruction of the original without a screen (all seven tracks, four
classes, six drivers). Rows: km/h without turbo for the four classes, lane
offset for classes 0, 1 and 2-3, and a bit per class where a full tank is
normally spent. The speed is the progress along the port's line on clean
passes, two seconds before a crash and four after it left out. Side roads use
the scale of their own nodes. share is how many of 256 passes take each side
road, by class. crash lists
the places where they crash: stage, node, road, side, kind and cases in 256
passes for each class."""
from pathlib import Path
import numpy as np

DATA=Path(__file__).with_name("pc_pace.npz")
KMH=21.49  # Q8 track units per 1/72 s
table=np.load(DATA)


def nodes(stage):
    """Rows of a main line, or of all the side roads when stage is None."""
    return table["side" if stage is None else f"stage{stage}"]


class Codes:
    """Share the 256 speed codes among the nodes, one group per order."""
    def __init__(self,rows,orders):
        rows=np.asarray(rows,dtype=float)
        orders=np.asarray(orders)
        self.centres=[]
        self.orders=[]
        self.lookup=np.zeros(len(rows),dtype=int)
        kinds,counts=np.unique(orders,return_counts=True)
        plain=kinds[counts.argmax()]
        sizes={k:min(6 if k<40 else 3,int(n)) for k,n in zip(kinds,counts) if k!=plain}
        sizes[plain]=250-sum(sizes.values())
        for kind in kinds:
            index=np.flatnonzero(orders==kind)
            centres,near=self.cluster(rows[index],sizes[kind])
            self.lookup[index]=near+len(self.centres)
            self.centres.extend(centres)
            self.orders.extend([int(kind)]*len(centres))
        assert len(self.centres)<=256
        error=np.abs(np.array(self.centres)[self.lookup]-rows)
        print("Speed codes",len(self.centres),"mean error km/h",error.mean(0).round(1))

    @staticmethod
    def cluster(rows,k):
        unique=np.unique(rows,axis=0)
        k=min(k,len(unique))
        # Deterministic start: evenly spaced along the summed speed.
        order=np.argsort(unique.sum(1),kind="stable")
        centres=unique[order[np.linspace(0,len(unique)-1,k).round().astype(int)]]
        for _ in range(30):
            near=((rows[:,None]-centres[None])**2).sum(2).argmin(1)
            centres=np.array([rows[near==i].mean(0) if (near==i).any() else centres[i] for i in range(k)])
        near=((rows[:,None]-centres[None])**2).sum(2).argmin(1)
        return list(centres),near


def pace(kmh,tier,model):
    return round(float(kmh*table["car"][tier][model]*KMH))


def headers(out,starts):
    """Lane, turbo and launch tables. starts gives the first node per line."""
    lanes=np.concatenate([nodes(i)[:,4:7] for i in range(7)]+[nodes(None)[:,4:7]])
    assert len(lanes)==starts
    out.write('static const int8_t pc_lane[3][%d] __attribute__((section(".tracks")))={\n'%((starts+1)//2))
    for column in lanes[::2].T:
        out.write("{"+",".join(map(str,column))+"},\n")
    out.write('};\nstatic const uint16_t boost_gain[4][20] __attribute__((section(".tracks")))={\n')
    for row in table["gain"]:
        out.write("{"+",".join(str(round(float(v)*KMH)) for v in row)+"},\n")
    out.write('};\nstatic const uint8_t boost_start[7][4] __attribute__((section(".tracks")))={\n')
    for row in table["start"]:
        out.write("{"+",".join(map(str,row))+"},\n")
    sites=table["crash"]
    out.write('};\nstatic const struct crash_site crash_sites[] __attribute__((section(".tracks")))={\n')
    for _,node,road,side,kind,*rate in sites:
        out.write("{%d,%d,%d,%d,{%s}},\n"%(node,road,kind,side,",".join(map(str,rate))))
    out.write('};\nstatic const uint8_t crash_base[8] __attribute__((section(".tracks")))={'
              +",".join(str(int((sites[:,0]<i).sum())) for i in range(8)))
    out.write('};\nstatic const uint16_t boost_car[11] __attribute__((section(".tracks")))={'
              +",".join(str(round(float(v)*256)) for v in table["boost_car"])+"};\n")


def boost_mask():
    return [int(v) for i in (*range(7),None) for v in nodes(i)[:,7]]
