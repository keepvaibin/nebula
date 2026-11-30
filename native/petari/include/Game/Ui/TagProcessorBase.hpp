#pragma once

#include "Game/Ui/CharStrmReader.hpp"
#include "Game/Ui/Rect.hpp"
#include <NebulaGpu.h>
#include <nebula_math.h>
#include "Game/Util/TextRuns.hpp"

namespace Ui {
    template < typename CharType >
    class TextWriterBase;

    // The text printed (`runs`), the place after the item met (`runPos`) and the end of the print (`runEnd`).
    template < typename CharType >
    struct PrintContext {
        TextWriterBase< CharType >* writer;
        f32 xOrigin;
        f32 yOrigin;
        u32 flags;
        const TextRuns* runs;
        TextRunPos runPos;
        TextRunPos runEnd;
    };

    template < typename CharT >
    class TagProcessorBase {
    public:
        typedef CharT CharType;
        typedef PrintContext< CharType > ContextType;

        enum Operation {
            OPERATION_DEFAULT,
            OPERATION_NO_CHAR_SPACE,
            OPERATION_CHAR_SPACE,
            OPERATION_NEXT_LINE,
            OPERATION_END_DRAW,
        };

        TagProcessorBase();

        virtual ~TagProcessorBase();
        // A code under ' ' met in a text run: a line feed or a tab; any other does nothing.
        virtual Operation Process(CharCode, ContextType*);
        virtual Operation CalcRect(Rect*, CharCode, ContextType*);
        // The alpha of the next character printed, when this processor sets one (and counts the character); false: the
        // writer's own alpha.
        virtual bool NextCharAlpha(u8*) { return false; }
        // A tag of a text in runs, as its typed record: the writer meets it where the text has it (context->runPos is the
        // place after it). A processor that knows no tags skips it.
        virtual Operation ProcessRunTag(const MessageTagRecord&, ContextType*) { return OPERATION_DEFAULT; }
        virtual Operation CalcRectRunTag(Rect*, const MessageTagRecord&, ContextType*) { return OPERATION_DEFAULT; }
        // A print starts over a text in runs (TextWriterBase::PrintRunsImpl): a processor that fades characters in starts
        // its count.
        virtual void BeginPrintRuns(const TextRuns*) {}

        void ProcessLinefeed(ContextType*);
        void ProcessTab(ContextType*);
    };
}  // namespace Ui
