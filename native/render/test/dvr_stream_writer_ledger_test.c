#include "../dvr_stream_writer_ledger.h"
#include <assert.h>
#include <stdio.h>

int main(void){
    DvrWriterLedger l;
    assert(dvr_writer_ledger_init(&l,8));
    DvrCmdTransformWriter w={.lifetime=101,.owner=10,.node=11,.resource=12,.skeleton=13,
        .kind=DVR_CMD_WRITER_BONE_WORLD,.base_register=25,.row_count=16,.palette_count=6,
        .bone={1,3,5,7,9,11},.group={.actor=20,.handle=21,.primary=10,.primary_node=11,.primary_lifetime=101}};
    float rows[72];for(unsigned i=0;i<72;i++)rows[i]=(float)i;
    dvr_writer_ledger_write(&l,25,16,rows,&w);
    assert(!l.overflow&&l.count==6&&l.markers==1);
    unsigned first=dvr_writer_ledger_matrix(&l,25,rows);
    assert(first&&!dvr_writer_ledger_matrix(&l,40,rows+60));
    w.row_offset=16;w.row_count=2;
    dvr_writer_ledger_write(&l,41,2,rows+64,&w);
    unsigned last=dvr_writer_ledger_matrix(&l,40,rows+60);
    assert(last&&last!=first&&l.markers==2);
    w.base_register=55;w.row_offset=0;w.row_count=3;w.palette_count=1;
    memset(w.bone,0,sizeof w.bone);w.bone[0]=11;
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    assert(dvr_writer_ledger_matrix(&l,55,rows+60)==last);
    dvr_writer_ledger_write(&l,56,1,rows+64,NULL);
    assert(!dvr_writer_ledger_matrix(&l,55,rows+60));
    assert(dvr_writer_ledger_matrix(&l,40,rows+60)==last);
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    assert(dvr_writer_ledger_matrix(&l,55,rows+60)==last);
    float changed[12];memcpy(changed,rows+60,sizeof changed);changed[3]+=1;
    dvr_writer_ledger_write(&l,55,3,changed,&w);
    assert(!dvr_writer_ledger_matrix(&l,55,changed)&&!dvr_writer_ledger_matrix(&l,40,rows+60));
    assert(dvr_writer_ledger_matrix(&l,25,rows)==first);
    dvr_writer_ledger_begin(&l);
    assert(!l.count&&!l.markers&&!dvr_writer_ledger_matrix(&l,25,rows));
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    w.group.handle++;
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    assert(!dvr_writer_ledger_matrix(&l,55,rows+60));
    w.lifetime++;w.group.primary_lifetime++;
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    assert(l.count==2&&dvr_writer_ledger_matrix(&l,55,rows+60));
    dvr_writer_ledger_write(&l,54,3,rows+60,&w);
    assert(l.overflow&&!dvr_writer_ledger_matrix(&l,55,rows+60));
    dvr_writer_ledger_release(&l);
    assert(dvr_writer_ledger_init(&l,1));
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    w.bone[0]++;
    dvr_writer_ledger_write(&l,55,3,rows+60,&w);
    assert(l.overflow&&!dvr_writer_ledger_matrix(&l,55,rows+60));
    dvr_writer_ledger_release(&l);
    puts("writer ledger: split bones, relocated slots, overwrite, conflicts, lifetime, bounds PASS");
    return 0;
}
