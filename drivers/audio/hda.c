#include "arkm/kernel.h"

arkm_xaudio_state_t arkm_xaudio = {0};

arkm_x7_audio_t arkm_x7_audio = {0};

spinlock_t arkm_x7_audio_lock = 0;

int arkm_x7_hda_verb(uint8_t codec, uint32_t verb, uint32_t* out) {
    if (!arkm_x7_audio.bar) return 0;

    volatile uint8_t* m = (volatile uint8_t*)(uint64_t)arkm_x7_audio.bar;
    volatile uint32_t* cmd = (volatile uint32_t*)(m + ARKM_XHDA_ICOI);
    volatile uint32_t* resp = (volatile uint32_t*)(m + ARKM_XHDA_ICII);
    volatile uint16_t* st = (volatile uint16_t*)(m + ARKM_XHDA_ICIS);

    for (uint32_t i = 0U; i < 50000U; ++i) {
        if (!(*st & 1U)) break;
        __asm__ volatile("pause");
    }
    if (*st & 1U) return 0;

    *st = 2U;
    *cmd = ((uint32_t)codec << 28) | verb;
    *st = 1U;
    for (uint32_t i = 0U; i < 100000U; ++i) {
        uint16_t q = *st;
        if ((q & 1U) == 0U && (q & 2U)) {
            uint32_t v = *resp;
            *st = 2U;
            if (out) *out = v;
            return 1;
        }
        __asm__ volatile("pause");
    }
    return 0;
}

int arkm_x7_hda_set_connection(uint8_t codec,uint8_t nid,uint8_t sel){uint32_t r;return arkm_x7_hda_verb(codec,((uint32_t)nid<<20)|(0x701U<<8)|sel,&r);}

int arkm_x7_hda_set_widget(uint8_t codec,uint8_t nid,uint8_t ctrl){uint32_t r;return arkm_x7_hda_verb(codec,((uint32_t)nid<<20)|(0x707U<<8)|ctrl,&r);}

int arkm_x7_hda_get_parameter(uint8_t codec,uint8_t nid,uint8_t parameter,uint32_t* out){
    return arkm_x7_hda_verb(codec,((uint32_t)nid<<20)|(0xF00U<<8)|parameter,out);
}

int arkm_x7_hda_configure(void) {
    /* Reuse a configured controller and its DMA buffers. Stop is not unload. */
    if (arkm_x7_audio.active) return 1;
    arkm_x7_hda_free();
    arkm_x7_audio.fail_stage=1U;
    uint8_t b=0,s=0,f=0;
    uint64_t bar=0;
    uint16_t vend=0,dev=0;
    uint8_t cmd=0;
    int found=arkm_x7_find_pci(0x04U,0x03U,0x00U,&b,&s,&f,&bar);
    if(!found) found=arkm_x8_find_pci_relaxed(0x04U,0x03U,0,&b,&s,&f,&bar,&vend,&dev,&cmd);
    if(!found || !bar) return 0;

    arkm_x_pci_enable_memory_only(b,s,f);
    arkm_x7_audio.bus=b; arkm_x7_audio.slot=s; arkm_x7_audio.func=f;
    arkm_x7_audio.bar=bar&~0xFULL;
    arkm_x7_audio.fail_stage=2U;
    if(!arkm_x_map_mmio_identity(arkm_x7_audio.bar,0x4000ULL)) {
        arkm_x7_audio.bar=0;
        return 0;
    }

    volatile uint8_t* m=(volatile uint8_t*)(uint64_t)arkm_x7_audio.bar;
    arkm_x7_audio.gcap=*(volatile uint16_t*)(m+ARKM_XHDA_GCAP);
    arkm_x7_audio.fail_stage=3U;
    if(!arkm_x7_audio.gcap) return 0;

    volatile uint32_t* gctl=(volatile uint32_t*)(m+ARKM_XHDA_GCTL);
    arkm_x7_audio.fail_stage=4U;
    *gctl&=~ARKM_XHDA_GCTL_CRST;
    for(uint32_t i=0;i<100000U;i++) {
        if(!(*gctl&ARKM_XHDA_GCTL_CRST)) break;
        __asm__ volatile("pause");
    }
    if(*gctl&ARKM_XHDA_GCTL_CRST) return 0;
    arkm_x7_audio.fail_stage=5U;
    *gctl|=ARKM_XHDA_GCTL_CRST;
    for(uint32_t i=0;i<100000U;i++) {
        if(*gctl&ARKM_XHDA_GCTL_CRST) break;
        __asm__ volatile("pause");
    }
    if(!(*gctl&ARKM_XHDA_GCTL_CRST)) return 0;

    arkm_x7_audio.fail_stage=6U;
    arkm_x7_audio.codec_mask=0;
    for(uint32_t i=0;i<100000U && !arkm_x7_audio.codec_mask;i++) {
        arkm_x7_audio.codec_mask=*(volatile uint16_t*)(m+ARKM_XHDA_STATESTS);
        if(!arkm_x7_audio.codec_mask) __asm__ volatile("pause");
    }
    if(!arkm_x7_audio.codec_mask) return 0;

    /* Root node 0 exposes function groups, not widgets.  Select the audio
     * function group by its Get Parameter(Function Group Type) response. */
    uint8_t codec=0;
    uint32_t root=0;
    int codec_found=0;
    arkm_x7_audio.fail_stage=7U;
    for(uint8_t c=0;c<15U;c++) {
        if(!(arkm_x7_audio.codec_mask&(1U<<c))) continue;
        if(arkm_x7_hda_get_parameter(c,0U,0x04U,&root)) {
            codec=c;
            codec_found=1;
            break;
        }
    }
    if(!codec_found) return 0;
    arkm_x7_audio.codec=codec;

    uint8_t fg_start=(uint8_t)((root>>16)&0xFFU);
    uint8_t fg_count=(uint8_t)(root&0xFFU);
    uint8_t audio_fg=0;
    arkm_x7_audio.fail_stage=8U;
    for(uint16_t fg=fg_start;fg<(uint16_t)fg_start+fg_count && fg<=0x7FU;fg++) {
        uint32_t fg_type=0;
        if(arkm_x7_hda_get_parameter(codec,(uint8_t)fg,0x05U,&fg_type) &&
           ((fg_type&0xFFU)==0x01U)) {
            audio_fg=(uint8_t)fg;
            break;
        }
    }
    if(!audio_fg) return 0;
    arkm_x7_audio.function_group=audio_fg;

    uint32_t widget_nodes=0;
    arkm_x7_audio.fail_stage=9U;
    if(!arkm_x7_hda_get_parameter(codec,audio_fg,0x04U,&widget_nodes)) return 0;
    uint8_t widget_start=(uint8_t)((widget_nodes>>16)&0xFFU);
    uint8_t widget_count=(uint8_t)(widget_nodes&0xFFU);
    uint8_t dac=0,pin=0;
    arkm_x7_audio.fail_stage=10U;
    for(uint16_t nid=widget_start;
        nid<(uint16_t)widget_start+widget_count && nid<=0x7FU;nid++) {
        uint32_t wc=0;
        if(!arkm_x7_hda_get_parameter(codec,(uint8_t)nid,0x09U,&wc)) continue;
        uint8_t wt=(uint8_t)((wc>>20)&0x0FU);
        if(wt==0x0U && !dac) dac=(uint8_t)nid; /* Audio Output Converter */
        if(wt==0x4U && !pin) pin=(uint8_t)nid; /* Pin Complex */
    }
    if(!dac || !pin) return 0;
    arkm_x7_audio.dac_nid=dac;
    arkm_x7_audio.pin_nid=pin;

    /* Find the DAC in the pin widget's connection list.  Short-form entries
     * are packed four per response; long-form entries are packed two per
     * response.  The selected connection is the actual list index. */
    uint32_t conn_info=0;
    arkm_x7_audio.fail_stage=11U;
    if(!arkm_x7_hda_get_parameter(codec,pin,0x0EU,&conn_info)) return 0;
    uint8_t conn_count=(uint8_t)(conn_info&0x7FU);
    int conn_long=(conn_info&0x80U)!=0U;
    int conn_found=0;
    uint8_t conn_select=0;
    for(uint16_t index=0;index<conn_count && !conn_found;) {
        uint32_t entries=0;
        if(!arkm_x7_hda_verb(codec,((uint32_t)pin<<20)|(0xF02U<<8)|index,&entries)) break;
        uint8_t per_response=conn_long?2U:4U;
        for(uint8_t j=0;j<per_response && index+j<conn_count;j++) {
            uint16_t entry=conn_long ? (uint16_t)((entries>>(16U*j))&0xFFFFU)
                                     : (uint16_t)((entries>>(8U*j))&0xFFU);
            uint8_t target=(uint8_t)(entry&0x7FU);
            if(target==dac) {
                conn_select=(uint8_t)(index+j);
                conn_found=1;
                break;
            }
        }
        index=(uint16_t)(index+per_response);
    }
    if(!conn_found) return 0;
    arkm_x7_audio.fail_stage=12U;
    if(!arkm_x7_hda_set_connection(codec,pin,conn_select)) return 0;

    /* Configure the output pin and converter.  D0/power commands are best
     * effort because some codecs do not expose every optional power verb. */
    arkm_x7_audio.fail_stage=13U;
    (void)arkm_x7_hda_verb(codec,((uint32_t)pin<<20)|(0x705U<<8),NULL);
    (void)arkm_x7_hda_verb(codec,((uint32_t)dac<<20)|(0x705U<<8),NULL);
    (void)arkm_x7_hda_set_widget(codec,pin,0x40U);
    uint32_t r=0;
    (void)arkm_x7_hda_verb(codec,((uint32_t)dac<<20)|(0x200U<<8)|0x0011U,&r);
    (void)arkm_x7_hda_verb(codec,((uint32_t)dac<<20)|(0x706U<<8)|((ARKM_X7_HDA_TAG&0xFU)<<4),&r);

    /* GCAP layout per Intel HDA: OSS[15:12], ISS[11:8], BSS[7:3].
     * Output stream descriptor 0 starts after all input descriptors. */
    arkm_x7_audio.output_streams=(uint8_t)((arkm_x7_audio.gcap>>12)&0x0FU);
    arkm_x7_audio.input_streams=(uint8_t)((arkm_x7_audio.gcap>>8)&0x0FU);
    arkm_x7_audio.fail_stage=14U;
    if(!arkm_x7_audio.output_streams) return 0;
    arkm_x7_audio.sample_bits=16U;
    arkm_x7_audio.channels=2U;
    arkm_x7_audio.format=0x0011U;
    arkm_x7_audio.stream=0U;
    arkm_x7_audio.stream_base=ARKM_XHDA_STREAM_BASE+
        ((uint32_t)arkm_x7_audio.input_streams*ARKM_XHDA_STREAM_STRIDE);

    /* Reset the selected output stream via SDnCTL byte 0 only; writing a
     * 32-bit value here would also touch the adjacent write-one-to-clear STS. */
    volatile uint8_t* sd=m+arkm_x7_audio.stream_base;
    volatile uint8_t* sdctl=(volatile uint8_t*)(sd+ARKM_XHDA_STREAM_CTL);
    arkm_x7_audio.fail_stage=15U;
    *sdctl|=1U;
    for(uint32_t i=0;i<10000U;i++) {
        if(*sdctl&1U) break;
        __asm__ volatile("pause");
    }
    if(!(*sdctl&1U)) return 0;
    *sdctl&=(uint8_t)~1U;
    for(uint32_t i=0;i<10000U;i++) {
        if(!(*sdctl&1U)) break;
        __asm__ volatile("pause");
    }
    if(*sdctl&1U) return 0;

    arkm_x7_audio.fail_stage=16U;
    arkm_x7_audio.bdl=pmm_alloc_page();
    for(uint32_t i=0;i<ARKM_X7_HDA_PAGES;i++) arkm_x7_audio.audio_pages[i]=pmm_alloc_page();
    int alloc_failed=(arkm_x7_audio.bdl==NULL);
    for(uint32_t i=0;i<ARKM_X7_HDA_PAGES;i++) if(!arkm_x7_audio.audio_pages[i]) alloc_failed=1;
    if(alloc_failed) {
        arkm_x7_hda_free();
        arkm_x7_audio.fail_stage=16U;
        return 0;
    }

    memset(arkm_x7_audio.bdl,0,PAGE_SIZE);
    if (!arkm_iommu_prepare_dma(b, s, f, (uint64_t)arkm_x7_audio.bdl,
                                PAGE_SIZE, 3U, NULL)) {
        arkm_x7_hda_free(); arkm_x7_audio.fail_stage=17U; return 0;
    }
    for (uint32_t pg=0U; pg<ARKM_X7_HDA_PAGES; ++pg) {
        if (!arkm_iommu_prepare_dma(b, s, f,
                                    (uint64_t)arkm_x7_audio.audio_pages[pg],
                                    PAGE_SIZE, 3U, NULL)) {
            arkm_x7_hda_free(); arkm_x7_audio.fail_stage=17U; return 0;
        }
    }
    /* DMA buffers and BDL are mapped before bus mastering is granted. */
    arkm_x_pci_enable_mem_busmaster(b,s,f);
    typedef struct { uint32_t lo,hi,len,flags; } bdle_t;
    bdle_t* bdl=(bdle_t*)arkm_x7_audio.bdl;
    uint32_t phase=0;
    for(uint32_t pg=0;pg<ARKM_X7_HDA_PAGES;pg++) {
        uint8_t* buf=(uint8_t*)arkm_x7_audio.audio_pages[pg];
        for(uint32_t i=0;i<PAGE_SIZE/4U;i++) {
            phase+=600U;
            uint8_t top=(uint8_t)(phase>>8);
            int16_t sm=(int16_t)(((int32_t)top-128)*180);
            ((int16_t*)buf)[i*2U]=sm;
            ((int16_t*)buf)[i*2U+1U]=sm;
        }
        bdl[pg].lo=(uint32_t)(uint64_t)buf;
        bdl[pg].hi=(uint32_t)((uint64_t)buf>>32);
        bdl[pg].len=PAGE_SIZE;
        bdl[pg].flags=(pg==ARKM_X7_HDA_PAGES-1U)?1U:0U;
    }
    arkm_x7_audio.bdl_phys=(uint64_t)arkm_x7_audio.bdl;
    *(volatile uint32_t*)(sd+ARKM_XHDA_STREAM_CBL)=ARKM_X7_HDA_CBL;
    *(volatile uint16_t*)(sd+ARKM_XHDA_STREAM_LVI)=ARKM_X7_HDA_PAGES-1U;
    *(volatile uint16_t*)(sd+ARKM_XHDA_STREAM_FMT)=arkm_x7_audio.format;
    *(volatile uint32_t*)(sd+ARKM_XHDA_STREAM_BDPL)=(uint32_t)arkm_x7_audio.bdl_phys;
    *(volatile uint32_t*)(sd+ARKM_XHDA_STREAM_BDPU)=(uint32_t)(arkm_x7_audio.bdl_phys>>32);
    __asm__ volatile("mfence" ::: "memory");
    arkm_x7_audio.active=1U;
    arkm_x7_audio.fail_stage=0U;
    return 1;
}

int arkm_x7_hda_play(uint8_t play) {
    uint64_t irq;
    arkm_lock_irqsave(&arkm_x7_audio_lock,&irq);
    if(!arkm_x7_audio.active) {
        arkm_unlock_irqrestore(&arkm_x7_audio_lock,irq);
        return 0;
    }
    volatile uint8_t* m=(volatile uint8_t*)(uint64_t)arkm_x7_audio.bar;
    volatile uint8_t* sdctl=(volatile uint8_t*)(m+arkm_x7_audio.stream_base+ARKM_XHDA_STREAM_CTL);
    volatile uint8_t* sdctl2=sdctl+2;
    if(play) {
        *sdctl2=(uint8_t)((*sdctl2&0x0FU)|((ARKM_X7_HDA_TAG&0x0FU)<<4));
        *sdctl|=(uint8_t)ARKM_XHDA_STREAM_RUN;
        for(uint32_t i=0;i<10000U;i++) {
            if(*sdctl&ARKM_XHDA_STREAM_RUN) break;
            __asm__ volatile("pause");
        }
        arkm_x7_audio.playing=((*sdctl&ARKM_XHDA_STREAM_RUN)!=0U);
        arkm_unlock_irqrestore(&arkm_x7_audio_lock,irq);
        return arkm_x7_audio.playing?1:0;
    }
    *sdctl&=(uint8_t)~ARKM_XHDA_STREAM_RUN;
    for(uint32_t i=0;i<10000U;i++) {
        if(!(*sdctl&ARKM_XHDA_STREAM_RUN)) break;
        __asm__ volatile("pause");
    }
    arkm_x7_audio.playing=0;
    /* Keep controller/BDL/audio pages allocated for the next PLAY request. */
    arkm_unlock_irqrestore(&arkm_x7_audio_lock,irq);
    return 1;
}

void arkm_x7_hda_free(void){if(arkm_x7_audio.bdl)pmm_free_page(arkm_x7_audio.bdl);for(uint32_t i=0;i<ARKM_X7_HDA_PAGES;i++)if(arkm_x7_audio.audio_pages[i])pmm_free_page(arkm_x7_audio.audio_pages[i]);memset(&arkm_x7_audio,0,sizeof(arkm_x7_audio));}

const char* arkm_x7_audio_status_name(void) {
    if (arkm_x7_audio.active) return arkm_x7_audio.playing ? "PLAYING" : "READY";
    if (arkm_xaudio.stream_ready) return "LEGACY HDA PLAYBACK READY";
    if (arkm_xaudio.ready || arkm_xaudio.codec_ready) return "LEGACY HDA READY";
    if (arkm_x7_audio.fail_stage) return "X7 HDA PROBE FAILED";
    return "NOT INITIALIZED";
}
