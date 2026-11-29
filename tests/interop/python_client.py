"""Drives a server built with this library through the official Python MCP client.

    python tests/interop/python_client.py build/dev/examples/mcp_weather_example

It connects three times over stdio, and the same three times over Streamable
HTTP, with the server started as `--http PORT`: as the client connects by
default (a `server/discover` probe, then the 2026-07-28 revision), with the
`initialize` handshake of the earlier revisions, and pinned to 2026-07-28
without a probe. Each time it lists the tools and calls them, completes the
arguments of a prompt and a template, and checks what the client made of every
answer, and under 2026-07-28 it subscribes to a resource and waits for its
update. It needs `pip install mcp` (2.3 or newer), and exits non-zero on the
first difference.
"""

import asyncio
import socket
import subprocess
import sys
import time

import anyio

from mcp import Client, StdioServerParameters, types
from mcp.client.subscriptions import ResourceUpdated
from mcp.shared.exceptions import MCPError


def check(label: str, actual: object, expected: object) -> None:
    if actual != expected:
        raise SystemExit(f"FAIL {label}: got {actual!r}, expected {expected!r}")
    print(f"ok   {label}")


async def exercise(
    server: StdioServerParameters | str,
    mode: str,
    version: str,
    modern: bool,
    pinned: bool = False,
) -> None:
    transport = "stdio" if isinstance(server, StdioServerParameters) else "http"
    tag = f"[{transport} {mode}]"
    progress: list[tuple[float, float | None, str | None]] = []

    async def on_progress(
        value: float, total: float | None, message: str | None
    ) -> None:
        progress.append((value, total, message))

    asked: list[str] = []

    async def on_elicit(context: object, params: types.ElicitRequestParams) -> types.ElicitResult:
        asked.append(params.message)
        return types.ElicitResult(action="accept", content={"confirm": True})

    async with Client(server, mode=mode, elicitation_callback=on_elicit) as client:
        check(f"{tag} protocol version", client.protocol_version, version)
        if not pinned:
            # A pinned client sends no discovery request, so it knows the
            # server only by the answers to its calls.
            info = client.server_info
            check(f"{tag} server name", info and info.name, "weather")
            check(f"{tag} server version", info and info.version, "1.0.0")
            check(
                f"{tag} instructions",
                client.instructions,
                "Forecasts for a few cities. Call cities first.",
            )
            check(
                f"{tag} tools capability",
                client.server_capabilities.tools is not None,
                True,
            )
            check(
                f"{tag} completions capability",
                client.server_capabilities.completions is not None,
                True,
            )

        tools = {tool.name: tool for tool in (await client.list_tools()).tools}
        check(
            f"{tag} tool names",
            list(tools),
            ["forecast", "cities", "download_archive", "watch", "set_home", "refresh_alerts"],
        )
        check(
            f"{tag} forecast description",
            tools["forecast"].description,
            "Get the forecast for a city",
        )
        check(
            f"{tag} tool titles",
            [tool.title for tool in tools.values()],
            [
                "Forecast",
                "Cities",
                "Download archive",
                "Watch for storms",
                "Set home city",
                "Refresh alerts",
            ],
        )
        # The hints a tool gives, in the order read-only, destructive,
        # idempotent, open world; one it does not give is None.
        check(
            f"{tag} tool hints",
            {
                name: tool.annotations
                and (
                    tool.annotations.read_only_hint,
                    tool.annotations.destructive_hint,
                    tool.annotations.idempotent_hint,
                    tool.annotations.open_world_hint,
                )
                for name, tool in tools.items()
            },
            {
                "forecast": (True, None, None, True),
                "cities": (True, None, None, False),
                "download_archive": (None, None, True, None),
                "watch": (True, None, None, None),
                "set_home": (None, None, True, False),
                "refresh_alerts": (None, None, True, None),
            },
        )
        check(
            f"{tag} forecast input schema",
            tools["forecast"].input_schema,
            {
                "additionalProperties": False,
                "properties": {
                    "city": {"description": "City name", "type": "string"},
                    "days": {"maximum": 7, "minimum": 1, "type": "integer"},
                },
                "required": ["city"],
                "type": "object",
            },
        )
        check(
            f"{tag} forecast output schema is an object's",
            (tools["forecast"].output_schema or {}).get("type"),
            "object",
        )
        # Only the modern revision allows an output schema that is not an object's.
        check(
            f"{tag} cities output schema",
            tools["cities"].output_schema,
            {"items": {"type": "string"}, "type": "array"} if modern else None,
        )

        result = await client.call_tool("forecast", {"city": "Oslo", "days": 2})
        check(f"{tag} forecast is not an error", result.is_error, False)
        check(
            f"{tag} forecast structured content",
            result.structured_content,
            {"sky": "clear", "temperature": 19.5},
        )
        check(
            f"{tag} forecast text",
            result.content[0].text,
            '{"sky":"clear","temperature":19.5}',
        )

        result = await client.call_tool("forecast", {"city": "Oslo"})
        check(
            f"{tag} a default argument applies",
            result.structured_content,
            {"sky": "clear", "temperature": 20.5},
        )

        result = await client.call_tool("forecast", {"city": "Oslo", "days": 9})
        check(f"{tag} bad arguments are a tool error", result.is_error, True)
        check(f"{tag} bad arguments text", result.content[0].text, "$.days must be at most 7")

        result = await client.call_tool("forecast", {"city": ""})
        check(f"{tag} a refusal is a tool error", result.is_error, True)
        check(f"{tag} refusal text", result.content[0].text, "city must not be empty")

        result = await client.call_tool("cities", {})
        check(f"{tag} cities text", result.content[0].text, '["Lima","Oslo"]')
        check(
            f"{tag} cities structured content",
            result.structured_content,
            ["Lima", "Oslo"] if modern else None,
        )

        result = await client.call_tool(
            "download_archive", {"city": "Lima"}, progress_callback=on_progress
        )
        check(f"{tag} a string is sent as text", result.content[0].text, "archive of Lima is ready")
        check(
            f"{tag} progress reports",
            progress,
            [(1.0, 3.0, "downloading"), (2.0, 3.0, "downloading"), (3.0, 3.0, "downloading")],
        )

        # The tool asks the person, through the client, before it acts.
        result = await client.call_tool("set_home", {"city": "Oslo"})
        check(f"{tag} an elicited answer is used", result.content[0].text, "the home city is now Oslo")
        check(f"{tag} the person was asked", asked, ["Make Oslo the home city?"])
        read = await client.read_resource("weather://home")
        check(f"{tag} a toolbox's resource reads what its tool set", read.contents[0].text, "Oslo")

        # Two calls of a second each run side by side.
        started = time.monotonic()
        async with anyio.create_task_group() as group:
            for city in ("Lima", "Oslo"):
                group.start_soon(client.call_tool, "watch", {"city": city, "seconds": 1})
        check(f"{tag} calls run side by side", time.monotonic() - started < 1.8, True)

        # A call the client gives up on is cancelled, and the server goes on.
        with anyio.move_on_after(0.3):
            await client.call_tool("watch", {"city": "Lima", "seconds": 60})
            raise SystemExit(f"FAIL {tag} a call of a minute returned at once")
        result = await client.call_tool("watch", {"city": "Oslo", "seconds": 0})
        check(f"{tag} served after a cancellation", result.content[0].text, "no storm warnings for Oslo")

        resources = (await client.list_resources()).resources
        check(
            f"{tag} resources",
            [str(r.uri) for r in resources],
            ["weather://about", "weather://home"],
        )
        templates = (await client.list_resource_templates()).resource_templates
        check(
            f"{tag} resource templates",
            [(t.uri_template, t.mime_type) for t in templates],
            [("weather://{city}/alerts", "application/json")],
        )
        read = await client.read_resource("weather://Oslo/alerts")
        check(f"{tag} a template is read", read.contents[0].text, '[{"in_hours":6,"kind":"snow"}]')
        read = await client.read_resource("weather://about")
        check(
            f"{tag} a resource is read",
            read.contents[0].text,
            "Forecasts are made up for the example.",
        )
        try:
            await client.read_resource("weather://Rome/alerts")
        except MCPError as error:
            check(f"{tag} a resource the function refuses", error.error.message, "no alerts are kept for Rome")
        else:
            raise SystemExit(f"FAIL {tag} a refused resource did not raise")

        if not pinned:
            resources_capability = client.server_capabilities.resources
            check(
                f"{tag} the server takes resource subscriptions",
                resources_capability and resources_capability.subscribe,
                True,
            )
        if modern:
            # A subscription watches the resources the server has, and is told
            # when one of them changes, and of no other.
            async with client.listen(
                resource_subscriptions=["weather://Oslo/alerts", "weather://nowhere"]
            ) as subscription:
                check(
                    f"{tag} a subscription's resources",
                    subscription.honored.resource_subscriptions,
                    ["weather://Oslo/alerts"],
                )
                await client.call_tool("refresh_alerts", {"city": "Lima"})
                await client.call_tool("refresh_alerts", {"city": "Oslo"})
                with anyio.fail_after(10):
                    event = await anext(subscription)
                check(f"{tag} a subscription's update", event, ResourceUpdated(uri="weather://Oslo/alerts"))
            result = await client.call_tool("refresh_alerts", {"city": "Oslo"})
            check(
                f"{tag} served after a subscription ends",
                result.content[0].text,
                "the alerts for Oslo are up to date",
            )

        prompts = (await client.list_prompts()).prompts
        check(
            f"{tag} prompt arguments",
            [(a.name, a.required) for a in prompts[0].arguments or []],
            [("city", True), ("days", False)],
        )
        prompt = await client.get_prompt("plan_trip", {"city": "Lima", "days": "2"})
        check(
            f"{tag} a prompt is rendered",
            prompt.messages[0].content.text,
            "Plan 2 days in Lima. Read the forecast first, and its alerts.",
        )

        # The city of the prompt and of the template is completed by the
        # function that the parameter names.
        completed = await client.complete(
            types.PromptReference(name="plan_trip"), {"name": "city", "value": "L"}
        )
        check(
            f"{tag} a prompt's argument is completed",
            (completed.completion.values, completed.completion.total, completed.completion.has_more),
            (["Lima"], 1, False),
        )
        completed = await client.complete(
            types.ResourceTemplateReference(uri="weather://{city}/alerts"),
            {"name": "city", "value": "O"},
            context_arguments={},
        )
        check(f"{tag} a template's variable is completed", completed.completion.values, ["Oslo"])
        completed = await client.complete(
            types.PromptReference(name="plan_trip"), {"name": "days", "value": "1"}
        )
        check(f"{tag} an argument without a provider", completed.completion.values, [])

        try:
            await client.call_tool("fly", {})
        except MCPError as error:
            check(f"{tag} unknown tool code", error.error.code, -32602)
            check(f"{tag} unknown tool message", error.error.message, "Unknown tool: fly")
        else:
            raise SystemExit(f"FAIL {tag} an unknown tool did not raise")


async def exercise_all(server: StdioServerParameters | str) -> None:
    await exercise(server, "auto", "2026-07-28", modern=True)
    await exercise(server, "legacy", "2025-11-25", modern=False)
    await exercise(server, "2026-07-28", "2026-07-28", modern=True, pinned=True)


def free_port() -> int:
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def wait_for_port(port: int, process: subprocess.Popen[bytes]) -> None:
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise SystemExit(f"FAIL the HTTP server exited with {process.returncode}")
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            return
        except OSError:
            time.sleep(0.05)
    raise SystemExit("FAIL the HTTP server did not start listening")


async def main() -> None:
    command = sys.argv[1]
    await exercise_all(StdioServerParameters(command=command))

    port = free_port()
    process = subprocess.Popen([command, "--http", str(port)])
    try:
        wait_for_port(port, process)
        await exercise_all(f"http://127.0.0.1:{port}/mcp")
    finally:
        process.terminate()
        process.wait(timeout=10)
    print("all interop checks passed")


asyncio.run(main())
