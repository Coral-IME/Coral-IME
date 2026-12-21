#include "coral/speech/streaming_recognizer.h"
#include <iostream>
#include <stdexcept>

using namespace coral::speech;
namespace {
void require(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
}
void transcript() {
    TranscriptAccumulator acc;
    require(acc.complete() && acc.preview_text().empty(), "Empty transcript");
    require(acc.apply({"one","我想睡",false}) && acc.apply({"one","我想睡觉",false}), "Partial updates");
    require(acc.preview_text()=="我想睡觉" && acc.final_text().empty() && !acc.complete(), "Partial replaced, not committed");
    require(acc.apply({"two","明天",false}) && acc.apply({"one","我想睡觉。",true}), "Interleaved sentences");
    require(acc.apply({"one","旧的结果",false}) && acc.apply({"one","我想睡觉。",true}), "Repeated events");
    require(acc.preview_text()=="我想睡觉。明天" && acc.final_text()=="我想睡觉。", "Late partial cannot overwrite final");
    require(acc.apply({"two","明天见。",true}) && acc.complete(), "All sentences completed");
    require(acc.final_text()=="我想睡觉。明天见。", "Final order and text");
}
void boundaries() {
    const std::uint8_t data[3200]{};
    require(valid_pcm_frame(data,sizeof(data)) && valid_pcm_frame(data,2), "PCM frame or tail");
    require(!valid_pcm_frame(nullptr,2) && !valid_pcm_frame(data,0) && !valid_pcm_frame(data,3) &&
        !valid_pcm_frame(data,32002), "Invalid PCM frame");
    TranscriptAccumulator acc;
    require(!acc.apply({"","x",false}) && !acc.apply({std::string(129,'x'),"x",true}), "Sentence ID bounds");
    require(!acc.apply({"one",std::string("a\0b",3),false}) && !acc.apply({"one","\xc0\x80",true}) &&
        !acc.apply({"one","\xed\xa0\x80",true}), "Malformed UTF-8");
    require(acc.apply({"one","有效文本",false}), "Valid UTF-8 accepted");
    require(!acc.apply({"one",std::string(65537,'a'),true}) && acc.preview_text()=="有效文本", "Invalid update preserves state");
    require(acc.apply({"one",std::string(65536,'x'),false}) && !acc.apply({"two","y",true}), "Aggregate bound");
    require(acc.apply({"one","",true}) && acc.apply({"two","新句子",true}) && acc.complete(), "Empty final and bounded replacement");
}
}
int main(int argc,char** argv) {
    try {
        if (argc==2 && std::string(argv[1])=="transcript") transcript();
        else boundaries();
        std::cout<<"Speech streaming tests passed\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
