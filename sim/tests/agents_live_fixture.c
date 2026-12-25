#include "agents_live_fixture.h"
#include "orb_model.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

void agents_live_publish(unsigned count)
{
    assert(count >= 4 && count <= ORB_MODEL_MAX_FOCUS);
    orb_model_reset();
    orb_session_t sessions[ORB_MODEL_MAX_SESSIONS] = {0};
    for (unsigned i = 0; i < count; i++) {
        orb_session_t *s = &sessions[i];
        s->agent = i == count - 1 ? ORB_AGENT_DOT : i % 2 ? ORB_AGENT_CODEX : ORB_AGENT_CLAUDE;
        if (i == count - 1) snprintf(s->id, sizeof(s->id), "dot");
        else snprintf(s->id, sizeof(s->id), "live-session-%u", i);
        snprintf(s->title, sizeof(s->title), "Firmware session %u with streaming activity", i);
        snprintf(s->project, sizeof(s->project), "Orb simulator fixtures");
        snprintf(s->reason, sizeof(s->reason), i == 0 ? "Review the pending build" : "Building and checking changes");
        snprintf(s->summary, sizeof(s->summary), "The current implementation is building while its full results remain available to read.");
        s->state = i == 0 ? ORB_SESSION_WAITING : ORB_SESSION_BUSY;
        s->updated = 1793196300 + i;
        s->can_message = true;
    }
    assert(orb_model_sessions_chunk(sessions, count, true, false));
    for (unsigned i = 0; i < count && i < ORB_MODEL_MAX_FOCUS; i++) {
        for (unsigned sequence = 0; sequence < 12; sequence++) {
            orb_agent_stream_t stream = {.seq = sequence, .at = 1793196300 + sequence,
                .state = ORB_SESSION_BUSY, .steps_count = 3};
            snprintf(stream.session, sizeof(stream.session), "%s", sessions[i].id);
            snprintf(stream.activity, sizeof(stream.activity), "Compiling and validating the current change");
            snprintf(stream.assistant.id, sizeof(stream.assistant.id), "answer-%u", sequence);
            snprintf(stream.assistant.text, sizeof(stream.assistant.text),
                "The shared admission path is rendering this populated session. Step %u retains every result while the next build and its checks continue.", sequence);
            for (unsigned step = 0; step < 3; step++) {
                orb_agent_step_t *s = &stream.steps[step];
                snprintf(s->id, sizeof(s->id), "step-%u-%u", sequence, step);
                snprintf(s->label, sizeof(s->label), "Validate session %u result %u with four build jobs", i, step);
                s->state = step == 2 ? ORB_STEP_RUNNING : ORB_STEP_DONE;
                s->kind = ORB_STEP_TOOL;
                s->has_added = s->has_removed = true;
                s->added = 42 + sequence; s->removed = 8;
            }
            assert(orb_model_apply_stream(&stream));
        }
    }
    orb_card_t card = {.kind = ORB_CARD_APPROVAL, .priority = ORB_PRIORITY_HIGH, .options_count = 2,
        .id = "live-approval", .session = "live-session-0", .title = "Run the local simulator build?",
        .body = "Review the command before allowing this synthetic fixture action.",
        .detail = "cmake --build sim/build -j4",
        .options = {{.id = "deny", .label = "Deny", .role = ORB_OPTION_CANCEL},
                    {.id = "allow", .label = "Allow", .role = ORB_OPTION_DEFAULT}}};
    assert(orb_model_upsert_card(&card));
    orb_message_t question = {.target = "dot", .text = "What is the current build doing?"};
    orb_model_complete_message_receipt(&question, ORB_SEND_DELIVERED, "Delivered", NULL);
    orb_agent_stream_t dot = {.session = "dot", .seq = 0, .state = ORB_SESSION_BUSY,
        .assistant = {.id = "dot-answer", .text = "The build is checking populated Agents, Sessions, streams and approval state."}};
    /* Dot may already have a stream in a small fixture. Append its next seq. */
    orb_agent_stream_t previous;
    if (orb_model_get_stream("dot", &previous)) dot.seq = previous.seq + 1;
    assert(orb_model_apply_stream(&dot));
    orb_model_set_connection(true, true);
    orb_stream_log_t log;
    assert(orb_model_get_stream_log("live-session-0", &log) && log.count == ORB_MODEL_STREAM_ROWS);
    printf("agents_live_fixture sessions=%u streams=%u card=1 dot=conversation log_rows=%zu\n",
        count, count < ORB_MODEL_MAX_FOCUS ? count : ORB_MODEL_MAX_FOCUS, log.count);
}
