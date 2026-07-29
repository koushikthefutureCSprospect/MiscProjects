import streamlit as st
from datetime import date

import yfinance as yf
from prophet import Prophet
from prophet.plot import plot_plotly
from plotly import graph_objs as go

start = "2017-01-01"
today = date.today().strftime("%Y-%m-%d")

st.title("Stock Prediction Website")

# User enters stock ticker
selected_stock = st.text_input("Enter a stock ticker:",placeholder="e.g. AAPL, TSLA, NVDA").upper()

# Prediction period
years = st.slider("Years of Prediction:", 1, 4)
period_days = years * 365


# Load stock data
@st.cache_data
def load_data(ticker):
    data = yf.download(ticker,start,today,auto_adjust=False)
    data.reset_index(inplace=True)

    # Handle newer yFinance MultiIndex format
    if hasattr(data.columns, "levels"):
        data.columns = data.columns.get_level_values(0)
    return data


# Only run when user enters a ticker
if selected_stock:
    data_load_state = st.text("Loading Data...")
    data = load_data(selected_stock)
    data_load_state.text("Loading Data... Done!")

    # Check if ticker exists
    if data.empty:
        st.error(f"Could not find data for '{selected_stock}'. ""Please enter a valid stock ticker.")

    else:
        # Raw data
        st.subheader("Raw Data")
        st.write(data.tail())

        # Historical stock graph
        def data_plot_raw():
            fig = go.Figure()
            fig.add_trace(go.Scatter(x=data["Date"],y=data["Open"],name="Stock Open",line=dict(color="green")))
            fig.add_trace(go.Scatter(x=data["Date"],y=data["Close"],name="Stock Close",line=dict(color="red")))
            fig.layout.update(title_text="Time Series Data",xaxis_rangeslider_visible=True)
            st.plotly_chart(fig)
        data_plot_raw()

# Forecasting and Predictions
        dataframe_train = data[["Date", "Close"]]
        dataframe_train = dataframe_train.rename(columns={"Date": "ds","Close": "y"})

        model = Prophet()

        model.fit(dataframe_train)
        future = model.make_future_dataframe(periods=period_days)
        forecast = model.predict(future)


        # Prediction graph
        st.subheader("Predicted Data")
        fig1 = plot_plotly(model,forecast)
        st.plotly_chart(fig1)

        # Forecast data table
        st.write(forecast.tail())